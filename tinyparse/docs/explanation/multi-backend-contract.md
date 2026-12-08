# Multi-backend plan and runtime contract

This document defines the boundary between tinyparse's shared grammar compiler
and its execution backends: the C bytecode VM, the generated C parser, the
generated Go parser, and future zero-FFI backends for Java (Android), JIT-able
JavaScript, and C#.
Every backend reads the same analyzed plan and produces byte-identical trees,
diagnostics, and exit statuses.

## Two-tier compiler architecture

```text
  .scm / .tpg grammar
         │
         ▼
  tinyparse_grammar (tp_ir + FIRST sets)
         │
         ▼
  Tier 1: Shared analyzed structured plan (src/plan.c)
  ├── Pointer-free constant pools (classes, FIRST masks, choice tables,
  │   literals, length-bucketed keywords, recover/inject/param metadata)
  ├── Extras plan (leading Space class, rest class, fast_peek eligibility,
  │   per-extra FIRST masks and 2-byte literal prefixes)
  ├── Pre-enter tail-call dispatch table (cycle-checked, held-extra safe)
  ├── Collapsed left-associative hidden precedence ladders
  └── Lexer plans (fused leading-class splits, fast_kind, goal redirects)
         │
         ├─────────────────────────────────────────┐
         ▼                                         ▼
  Tier 2A: Structured AOT backends          Tier 2B: Bytecode lowerer + VMs
  - C: SL-Single-Switch (emitparser.c)      - C VM: vmcompile.c + vm.c + token.c
  - Go: Zero-FFI per-rule AOT (emitgo.c)    - Future portable Java / JS / Go / C#
  - Future C# / Java / JIT-JS AOT:            bytecode VMs over flat int[]/byte[]
    per-rule functions + thin trampoline
```

Tier 1 keeps every grammar analysis and optimization in one place while
preserving subtree structure:

- **Structured AOT backends (Tier 2A)** consume Tier 1 directly. They keep
  register-local savepoints in call-free subtrees, `1/2/4/8`-byte deduplicated
  choice tables, single-byte FIRST equality checks, `switch(len)` keyword
  filters, and fused 256-byte byte-class lookup loops without decompiling flat
  bytecode.
- **Bytecode lowerers and VMs (Tier 2B)** lower Tier 1 into flat index-addressed
  instruction arrays. The C VM (`vm.c`) allocates plan tables lazily so tight
  fixed memory grants and minimal static `tables.c` grammars stay compact; AOT
  code generation builds them eagerly in its own arena.

## Target constraints and control-flow shapes

Every backend is **stackless**: rule call frames and backtrack savepoints live
in flat growable arrays, never on the host call stack, so deeply nested input
cannot trigger `StackOverflowError` (Java/Android), uncatchable
`StackOverflowException` (C#), `RangeError` (JavaScript), or C stack overflow.

| Target | Control-flow shape | Hard platform constraints respected |
|--------|--------------------|-------------------------------------|
| **C (VM)** | Single flat `switch (op)` loop over `tp_program` + `tp_token_program` | Freestanding C11, zero static mutables, arena-allocated |
| **C (AOT)** | Single-switch stackless function (`SL-Single-Switch`, `goto` + `switch (fr->pc)`) | Strict ISO C11 (no computed `&&label`), zero static mutables |
| **Go (AOT)** | Per-rule functions with function-local `goto` + flat `g<id>_ruleFns`/`g<id>_ladderFns` dispatch arrays initialized in `init()` (`src/emitgo.c`, `CGO_ENABLED=0`) | No Duff's-device `case` inside nested blocks; unused labels/vars/imports are compile errors; `init()` avoids package-level init cycles with embedded injection units |
| **C# (AOT)** | Per-rule methods with local `goto` + thin outer trampoline | Stays small per method so RyuJIT tracks locals (`lvTracked`) without minopts fallback |
| **Java / Android (AOT or VM)** | Per-rule `static` methods with structured `if`/`while`/`switch` + `switch (ruleID)` trampoline (~2 KB bytecode for 250 rules), **or** ~1,000-LoC portable bytecode VM over `int[]`/`byte[]` | No `goto`; JVM hard cap `< 65,536` bytecode bytes/method; ART `huge_method_threshold` (`10,000` DEX code units) |
| **JIT-able JavaScript (AOT or VM)** | Per-rule monomorphic functions over `Uint8Array`/`Int32Array` + trampoline, **or** compact typed-array bytecode VM | No `goto`; small monomorphic functions avoid JIT huge-function bailouts and GC pressure |

In per-rule AOT targets (Java, Go, JS, C#):

- Call-free combinators and token lexers compile to native structured
  `if`/`while`/`switch` loops with local variables — never an unstructured
  token-bytecode `switch (pc)` loop.
- Only rule bodies containing suspension points (`CALL`, `INJECT`,
  `PARSE_DEFERRED`) emit a small per-rule `switch (frPc)` over their resume
  points.
- Each collapsed precedence ladder compiles to a dedicated small helper
  function parameterized by entry `step` rather than falling through across
  separate rule functions.

## Flat primitive runtime layout

Zero-FFI backends allocate zero heap objects per CST node, frame, or savepoint.
All mutable parse state lives in flat primitive arrays (`byte[]`/`int[]` in
Java, `[]byte`/`[]int32` in Go, `Uint8Array`/`Int32Array` in JS,
`byte[]`/`int[]` or value-type arrays in C#):

### CST nodes (8 × `int32` = 32 bytes per node)

Nodes are appended in pre-order to one flat array (`nodes[id * 8 + slot]` or a
value struct of eight 32-bit integers). `NO_INDEX = -1` (`0xFFFFFFFFu`).

| Offset | Field | Meaning |
|--------|-------|---------|
| `0` | `kind` | Dense symbol ID (rule, token, literal, or alias) |
| `1` | `field` | Field symbol ID, or `NO_SYMBOL` |
| `2` | `start_byte` | Inclusive byte offset in UTF-8 input |
| `3` | `end_byte` | Exclusive byte offset in UTF-8 input |
| `4` | `parent` | Parent node index, or `NO_INDEX` at root |
| `5` | `first_child` | First child node index, or `NO_INDEX` for a leaf |
| `6` | `next_sibling` | Next sibling node index, or `NO_INDEX` at tail |
| `7` | `flags_and_count` | Child count (or separate `child_count` + `flags`/`language` slots when language injection is enabled) |

### Call frames, savepoints, and held extras

- **Call frame stack (`frames[]`):** `rule_id`, `pc`, `ladder_step`, `flags`
  (`HIDDEN`, `TRANSPARENT`, `LAZY_HIDDEN`, `SEQ_ITEM`), `kind`, `field`,
  `alias`, `node_or_sink_start`, `start_byte`, `saved_node_count`, `saved_pos`,
  `saved_sink_count`, `saved_held_mark`, `saved_content_end`, `slot_count`.
- **Savepoint stack (`saves[]`):** `saved_node_count`, `saved_pos`,
  `saved_sink_count`, `saved_held_mark`, `saved_content_end`, `saved_mask_lo`,
  `saved_mask_hi`, `reps_or_step`, `recover_id`, `recover_start`,
  `recover_fired`.
- **Child sink stack:** One flat `int32` array of child node indices shared
  across frames by slice `[sink_base, sink_top)`, avoiding per-frame child
  allocations.
- **Held-extras queue (`held[]`):** Flat records `(symbol, start_byte,
  end_byte, attach)` with a monotonic mark (`uint64` or `(head, tail)` pair)
  so backtracking restores pending leading trivia without copying.

## Semantic invariants required of every backend

Every backend must match the C VM byte-for-byte on CST nodes, spans, fields,
aliases, extras attachment, diagnostics, and exit status:

1. **Lazy-hidden rule wrapping:** A `HIDDEN` unaliased rule emits children
   directly into its parent sink. If it produced exactly 1 child, stamp the
   call's `field` onto that child and omit the wrapper node; if 0 or `>= 2`
   children, materialize the wrapper node and reparent that slice.
2. **Held leading-extra flush boundaries:** Leading-attached extras
   (`attach: leading`) wait in the held queue until the next `extras` scan or
   explicit flush. Pre-enter tail-call dispatch and collapsed precedence
   ladders are bypassed whenever `held_pending != 0`, and a rule-root `CHOICE`
   that skips duplicate `extras` flushes pending held extras into its own child
   sink before dispatching.
3. **Whitespace `fast_peek` and retry:** Peeking past a leading pure
   single-byte whitespace extra (`space_fast_class_id`) inside FIRST-set
   rejection is enabled only when `!uses_recover && !uses_slots &&
   !has_error_extra && !has_plugs`. On a syntax error with `fast_peek == 1`,
   the parse resets builder/diagnostics/state cleanly and retries once with
   `fast_peek = 0` so the reported syntax-error position and expected-set match
   the unpeeked parse.
4. **Possessive PEG token matching:** Token repeats and choices are possessive
   (once an iteration or alternative succeeds and commits, later failure never
   backtracks into it). Bounded repeats `(repeat min max body)` must commit
   each matched iteration. Nested `not-keyword` guards keep independent span
   start marks.
5. **Lex-goal-aware FIRST sets:** A rule or choice FIRST mask resolves token
   references across the union of all static lex-goal redirect targets for that
   trigger symbol (and marks parametrized triggers open), so FIRST-set
   rejection stays sound under any active lexical goal (disabled only when
   `param_goal_count > 0`).
6. **Adaptive rule memo (VM backends):** Any VM executing `tail_dispatch` or
   collapsed `ladders` bypasses them when `memo_active || has_plugs ||
   memo_threshold == 0`, and counts `call_attempts` on entry so pathological
   backtracking still activates the rule memo within budget.

## Tier 1 entry points (`src/plan.c`)

Every backend consumes the following analyses from `src/plan.c`:

| Analysis | Entry point | Consumers |
|---|---|---|
| Extras & `fast_peek` eligibility | `tp_plan_build_extras` | `vm.c`, `emitparser.c`, `emitgo.c` |
| Choice 256-entry dispatch bitmasks | `tp_plan_build_choice` | `vmcompile.c`, `emitparser.c`, `emitgo.c` |
| Direct rule-call unwrapping | `tp_plan_unwrap_rule_call` | `plan.c`, `emitparser.c`, `emitgo.c` |
| Pre-enter tail-call dispatch | `tp_plan_analyze_tail` | `vm.c`, `emitparser.c`, `emitgo.c` |
| Collapsed hidden precedence ladders | `tp_plan_detect_ladders` | `vm.c`, `emitparser.c`, `emitgo.c` |
| Leading single-byte lex-choice split | `tp_plan_split_lex_choice` | `plan.c`, `token.c`, `emitparser.c`, `emitgo.c` |
| Reserved-word length buckets | `tp_plan_build_keywords` | `emitparser.c`, `emitgo.c` |
| Deduplicated lex-goal redirects | `tp_plan_build_goal_redirects` | `emitparser.c`, `emitgo.c` |

## Go AOT backend (`src/emitgo.c`)

`tinyparse go GRAMMAR --out FILE.go [--lib] [--package NAME]` (C API:
`tinyparse_emit_go`) emits a single self-contained, zero-FFI Go source file
(`CGO_ENABLED=0`, zero `unsafe`, zero third-party dependencies).

- **Multi-grammar language injection:** When a grammar uses `(inject ...)`,
  `emitgo.c` recursively bundles the host (`g0`) and every embedded grammar
  (`g1..gK`) into one unified symbol table (`tpSymbolNames`) so spliced nodes
  require no runtime re-interning. Splicing runs an isolated `NewParser()` on
  the matched byte span and copies the embedded CST iteratively (O(1) Go stack)
  while shifting byte offsets and stamping `NodeLanguages`.
- **Deferred slots and parametrized lex goals:** Emits compact
  `g<id>_scanParam_<c>(pos, param)` matchers, slot-scope push/pop on rule
  entry/exit, and slot-save push/restore/commit around speculative combinators.
- **Reusable parser and public Go API:** `NewParser().Parse([]byte)` reuses
  the flat `nodes`/`frames`/`saves`/`sinks`/`held` slices across parses.
  `SetFlag(name, set)` sets a context flag for the parses to come, as
  `tinyparse_parser_set_flag` does in C.
  `Tree` exposes `NodeCount`, `Kind`, `Field`, `StartByte`, `EndByte`,
  `Parent`, `FirstChild`, `NextSibling`, `ChildCount`, `IsMissing`,
  `SymbolName`, `KindName`, `FieldName`, and `LanguageName`.
- **Differential gate:** `mise run gate:go-diff` (`--full` for the entire
  JSON, fence, heredoc, shell, JavaScript, and TypeScript corpora plus
  10,000-deep JSON and 5,000-deep shell stack-safety checks) holds the
  generated Go parsers byte-identical to the C VM.
