/*
** inject.c -- language injection: parse a span with an embedded grammar (W62).
**
** Language injection is the marquee Phase 11 capability: a region of one
** grammar's source is parsed by ANOTHER grammar and spliced into one composite
** tree, with each region carrying the language it was parsed by. A grammar marks
** the region declaratively:
**
**     (inject grammar: std.javascript content: REGION)
**
** REGION is an ordinary sub-pattern that delimits the embedded span. When the
** executor reaches the inject node it first matches REGION (so the host parser
** advances over the span exactly as it would over any sub-pattern), then it
** re-parses those same bytes with the embedded grammar -- named by `grammar:',
** resolved and compiled once at COMPILE time through the engine's module
** resolver (grammar.c) so the parse path never reads the filesystem -- and
** splices the embedded tree under an `injection' node.
**
** The child runs as an INLINE sub-parse: a synchronous parse over the span via a
** throwaway sub-parser that goes through the same lifecycle transition as any
** parser (tp_parser_run). Nothing suspends: the host VM simply calls into the
** child and continues with its tree. The child still gets full isolation (its own
** builder, diagnostics, lexical goals, and backtrack stack) because it is a wholly
** separate sub-parser.
**
** Three pieces of plumbing make the splice sound:
**   - OFFSET MAPPING: the child parses the span as if it began at byte 0, so every
**     child node's [start,end) is shifted by the span's absolute start when copied.
**   - RE-INTERNING: the child's kind/field names live in the child grammar's
**     interner; they are interned afresh into the HOST grammar's interner so the
**     composite tree names every node through one table.
**   - LANGUAGE TAG: every spliced node (and the injection node) is stamped with
**     the embedded grammar's name, surfaced by --dump-tree as a `[lang]'
**     annotation -- internal CST metadata, never a public API accessor.
**
** Freestanding: every allocation comes from the host parser's arena.
*/
#include "internal.h"

/* ** The fixed inputs of one injection splice, threaded through the copy. */
typedef struct tp_inject_copy {
    tp_tree_builder      *builder;
    tp_interner          *host_interner;
    const tinyparse_tree *child;
    uint32_t              span_start;
    uint32_t              language_tag;
    int                   too_deep;
} tp_inject_copy;

/* ** One node to copy: its source index, the host parent it belongs under, and
** its depth from the splice root. */
typedef struct tp_inject_copy_call {
    uint32_t child_index;
    uint32_t host_parent;
    uint32_t depth;
} tp_inject_copy_call;

/* ** Copy the embedded subtree rooted at call->child_index (in copy->child) into
** the host builder as a descendant of call->host_parent, shifting byte spans by
** span_start, re-interning kind/field names into host_interner, and stamping
** language_tag on every node. Returns the new host node index, or TP_NO_INDEX
** on allocation failure or when the subtree is nested past TP_NESTING_LIMIT
** (copy->too_deep is set). */
static uint32_t tp_inject_copy_node(tp_inject_copy *copy,
                                    const tp_inject_copy_call *call)
{
    const tp_node *src;
    uint32_t       kind  = TP_NO_SYMBOL;
    uint32_t       field = TP_NO_SYMBOL;
    uint32_t       node;
    uint32_t       walk;
    uint32_t       previous = TP_NO_INDEX;
    uint32_t       child_count = 0;
    uint32_t       first = TP_NO_INDEX;

    if (call->depth >= TP_NESTING_LIMIT) {
        copy->too_deep = 1;
        return TP_NO_INDEX;
    }
    src = tp_segment_node(copy->child->segments, call->child_index);

    /* Re-intern the child's names into the host interner. The child interner names
    ** them; the host tree reads only its own interner, so each name is interned
    ** afresh and the new id used. This runs once per spliced node -- off the
    ** per-token hot path -- so interning here is sound. */
    if (src->kind != TP_NO_SYMBOL)
        kind = tp_intern(copy->host_interner,
                         tp_intern_name(copy->child->interner, src->kind));
    if (src->field != TP_NO_SYMBOL)
        field = tp_intern(copy->host_interner,
                          tp_intern_name(copy->child->interner, src->field));

    node = tp_tree_builder_push(copy->builder, kind, field,
                                src->start_byte + copy->span_start,
                                src->end_byte + copy->span_start,
                                call->host_parent);
    if (node == TP_NO_INDEX)
        return TP_NO_INDEX;
    tp_tree_builder_node(copy->builder, node)->flags        = src->flags;
    tp_tree_builder_node(copy->builder, node)->language_tag = copy->language_tag;

    /* Copy the children in source order, threading sibling links. The builder may
    ** grow (and move) during a child copy, so re-fetch the parent's record by
    ** index every time rather than holding a pointer across the recursion. */
    walk = src->first_child;
    while (walk != TP_NO_INDEX) {
        tp_inject_copy_call child = { walk, node, call->depth + 1 };
        uint32_t copied = tp_inject_copy_node(copy, &child);
        if (copied == TP_NO_INDEX)
            return TP_NO_INDEX;
        if (first == TP_NO_INDEX)
            first = copied;
        if (previous != TP_NO_INDEX)
            tp_tree_builder_node(copy->builder, previous)->next_sibling = copied;
        previous = copied;
        child_count++;
        walk = tp_segment_node(copy->child->segments, walk)->next_sibling;
    }
    tp_tree_builder_node(copy->builder, node)->first_child = first;
    tp_tree_builder_node(copy->builder, node)->child_count = child_count;
    return node;
}

/* ** Parse the span [span_start, span_end) of the host input with the embedded
** grammar, then splice the embedded tree (offset-mapped, re-interned, language-
** tagged) as the children of an injection node, which is itself appended to the
** caller's sink-of-indices. Returns 1 on success (the injection node was emitted),
** 0 on allocation failure or when the embedded tree is nested past
** TP_NESTING_LIMIT (the parser's limit_exceeded flag is set and a parse.depth
** diagnostic recorded). A failed embedded parse is NOT a host-parse failure:
** the embedded tree (with its own ERROR/diagnostics) is spliced regardless, so a
** malformed embedded region is contained under the injection node rather than
** derailing the host parse.
**
** `append' is the host's "push a node index into the active child sink" callback,
** so this function serves both executors (parse.c's tp_sink and vm.c's tp_vm_sink)
** without depending on either's sink type. */
int tp_inject_run(tinyparse_parser *host, const tp_ir *inject,
                  uint32_t span_start, uint32_t span_end,
                  int (*append)(void *sink_user, uint32_t node_index),
                  void *sink_user)
{
    tinyparse_grammar *embedded = inject->embedded_grammar;
    uint32_t             language_tag = inject->language_symbol;
    uint32_t             injection_node;
    uint32_t             interned_lang;
    tinyparse_string   lang_name;
    tinyparse_result   sub_result;
    /* W17-3 native nesting: the host's registered language entry for this region's
    ** language, if any. When set, it supplies the embedded grammar AND (optionally)
    ** a separately-compiled generated parser's run function, so a generated host
    ** parser can drive a generated embedded parser without linking it directly.
    ** registered_parse stays NULL for the dynamic / unregistered case, in which the
    ** region is parsed by the in-process VM over `embedded' exactly as before. */
    const tinyparse_language_entry *registered;
    tinyparse_result (*registered_parse)(tinyparse_parser *) = 0;
    tinyparse_parser   sub;

    /* The injection node spans the whole embedded region and carries the language
    ** tag, so the dump shows a clear `injection [lang]' boundary. Its kind name is
    ** the fixed marker "injection", interned into the host grammar's interner. */
    injection_node = tp_tree_builder_push(&host->builder,
                                          tp_intern_c(&host->grammar->interner,
                                                      "injection"),
                                          TP_NO_SYMBOL, span_start, span_end,
                                          TP_NO_INDEX);
    if (injection_node == TP_NO_INDEX)
        return 0;
    tp_tree_builder_node(&host->builder, injection_node)->language_tag = language_tag;

    /* The language tag's printable name lives in the inject IR's own grammar (it
    ** was interned there at compile time); re-intern it into the host interner so
    ** the host tree names it. Recompute it here rather than trust the compile-time
    ** id, which belongs to the host interner already (the inject form interned the
    ** name into the host grammar's interner at compile time -- see grammar.c), so
    ** language_tag is already a host id. interned_lang keeps that explicit. */
    lang_name     = tp_intern_name(&host->grammar->interner, language_tag);
    interned_lang = tp_intern(&host->grammar->interner, lang_name);
    tp_tree_builder_node(&host->builder, injection_node)->language_tag = interned_lang;

    /* Resolve the embedded language through the engine's registry by name (W17-3).
    ** A registration takes precedence over the compile-time embedded_grammar: it
    ** supplies the grammar whose interner names the spliced nodes AND, when the host
    ** registered a generated parser, the run function that re-parses the region
    ** natively. When nothing is registered, fall back to the inject IR's own
    ** compile-time embedded_grammar (the in-grammar injection case), parsed by the
    ** VM. This is how a host binary names a language without linking it: the
    ** registration wires the two separately-compiled parsers at runtime. */
    registered = tp_engine_find_language(host->engine, lang_name);
    if (registered != 0) {
        if (registered->grammar != 0)
            embedded = registered->grammar;
        registered_parse = registered->parse;
    }

    if (embedded == 0) {
        /* No embedded grammar resolved (it should have failed at compile time):
        ** emit the bare injection node so the structure is visible, then stop. */
        return append(sink_user, injection_node);
    }

    /* Build a throwaway sub-parser over the span bytes and run an executor on
    ** it (below). The sub-parser shares the host arena (so
    ** its nodes outlive this call for the splice) and the host engine (so embedded
    ** (class NAME) bindings and module wiring resolve), but it has its OWN builder,
    ** diagnostics, input buffer, and grammar -- full isolation. */
    sub.engine         = host->engine;
    sub.grammar        = embedded;
    sub.start_symbol   = embedded->start_symbol;
    sub.arena          = host->arena;
    sub.input          = host->input + span_start;
    sub.input_length   = span_end - span_start;
    sub.input_capacity = span_end - span_start;
    sub.state          = TP_PARSER_ACCEPTING;
    sub.builder.arena  = host->arena;
    sub.builder.segments = 0;
    sub.builder.segment_capacity = 0;
    sub.builder.count  = 0;
    sub.builder.capacity = 0;
    sub.diagnostics.arena = host->arena;
    sub.diagnostics.items = 0;
    sub.diagnostics.count = 0;
    sub.diagnostics.capacity = 0;
    sub.tree         = 0;
    sub.push_failed  = TINYPARSE_OK;
    sub.limit_exceeded = 0;
    sub.context      = 0;
    sub.slot_save_stack    = 0;
    sub.slot_save_count    = 0;
    sub.slot_save_capacity = 0;
    sub.slot_scopes        = 0;
    sub.slot_scope_count    = 0;
    sub.slot_scope_capacity = 0;
    /* The embedded grammar may itself declare parametrized goals; give the
    ** sub-parser its own param-stack array (from the shared host arena, like the
    ** sub-parser's other allocations) rather than leaving it unallocated, so the
    ** host and an injected grammar are initialized identically. 0 when the embedded
    ** grammar has no parametrized goals. On allocation failure fall back to 0; the
    ** failure surfaces as the embedded parse's own OOM rather than aborting the host. */
    if (!tp_param_stacks_alloc(host->arena, embedded, &sub.param_stacks))
        sub.param_stacks = 0;

    /* Run the embedded parse over the span. Two modes (W17-3):
    **   - NATIVE NESTING: when the host registered a generated parser for this
    **     language, drive its run function (registered_parse) over the sub-parser.
    **     The generated parser builds the SAME arena CST the VM would (vm-diff /
    **     cc-diff), so the spliced subtree is byte-identical -- a generated host
    **     parser nesting a generated embedded parser yields the same tree as the VM.
    **   - DYNAMIC: otherwise the inline child runs the in-process bytecode VM
    **     (tp_execute_vm) over the span -- today's behavior, unchanged.
    ** Either way the parse is a SUPERVISED, isolated child: it has its own builder,
    ** diagnostics, grammar, and input window, sharing only the host arena so its
    ** nodes outlive this call for the splice. A failed embedded parse is contained
    ** -- its tree (with its own ERROR/diagnostics) is spliced under the language-
    ** tagged injection node regardless, so the host tree and process are untouched.
    ** Injection depth is bounded by injection nesting (a generated host parser runs
    ** registered_parse synchronously over the fully-known span, with no suspension),
    ** not by input depth. */
    if (registered_parse != 0)
        sub_result = registered_parse(&sub);
    else
        sub_result = tp_parser_run(&sub, tp_execute_vm);
    (void)sub_result;
    if (sub.limit_exceeded) {
        host->limit_exceeded = 1;
        tp_diag_error(&host->diagnostics, "parse.depth",
                      "error: tree is nested too deeply",
                      span_start, span_end, "tree is nested too deeply");
        return 0;
    }

    /* Splice the embedded tree's root subtree under the injection node, mapping
    ** the child's relative offsets back to absolute host positions and re-interning
    ** every name into the host interner. The child tree's root is the embedded
    ** start rule's node; we splice the root itself so the embedded document's own
    ** top node (e.g. JSON `Document') appears under the injection node. */
    if (sub.tree != 0 && sub.tree->node_count > 0) {
        tp_inject_copy copy;
        uint32_t       copied;
        copy.builder        = &host->builder;
        copy.host_interner  = &host->grammar->interner;
        copy.child          = sub.tree;
        copy.span_start     = span_start;
        copy.language_tag   = interned_lang;
        copy.too_deep       = 0;
        {
            tp_inject_copy_call root_call = { sub.tree->root, injection_node, 0 };
            copied = tp_inject_copy_node(&copy, &root_call);
        }
        if (copied == TP_NO_INDEX) {
            if (copy.too_deep) {
                host->limit_exceeded = 1;
                tp_diag_error(&host->diagnostics, "parse.depth",
                              "error: tree is nested too deeply",
                              span_start, span_end, "tree is nested too deeply");
            }
            return 0;
        }
        tp_tree_builder_node(&host->builder, injection_node)->first_child = copied;
        tp_tree_builder_node(&host->builder, injection_node)->child_count = 1;
        tp_tree_builder_node(&host->builder, copied)->next_sibling = TP_NO_INDEX;
    }

    return append(sink_user, injection_node);
}
