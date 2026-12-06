# The intermediate representation, optimizer, and dual backends

This document describes Tinyscript's mid-level intermediate representation
(`ta_ir`), its type-driven optimization pipeline, and the separation of code
generation into two independent backends: **Register Bytecode** (for
Tinyscript's native freestanding C11 interpreter) and **WebAssembly** (for
external JIT-compiling WebAssembly hosts and inspection).

Read [`docs/compiler.md`](compiler.md) first for the front end (parsing,
scanning, name resolution, object shapes, and lowering from the syntax tree).
Together, `compiler.md` and this document give the complete design—both how
the compiler works today and the exact architecture being implemented.

## Why this layer exists: fixing the WASM round-trip inversion

Today, Tinyscript compiles every function through one path:

```text
syntax tree → resolve → lower-tree*.c → ta_ir → ta_ir_represent → emit.c (.wasm)
                                                                       │
                                           ┌───────────────────────────┘
                                           ▼
                       wasm.c (decode .wasm + pattern matchers)
                         → prepare.c (leaf regions + return tables)
                         → bytecode.c (stack-to-register re-lifter)
                         → interpreter.c (ta_run_bc + ta_executor_run fallback)
```

That creates four concrete problems:

1. **Inverted pipeline.** Lowering already builds a typed tree (`ta_ir`),
   then `src/emit.c` immediately flattens it into stack-based WebAssembly
   bytes. Moments later, `ta_tinyscript_prepare` (`src/wasm.c`) decodes those
   exact LEB128 bytes back into flat stack instructions and runs three
   overlapping C pattern matchers—`wasm.c` (`packs_word`, `dispatch_pad`,
   `TA_REG_DISPATCH_1`), `src/prepare.c` (`ta_prepare_regions`,
   `ta_return_table`), and `src/bytecode.c` (`ta_compile_bytecode`)—to
   reconstruct 8-byte register bytecode (`ta_bc_op`) for `ta_run_bc`.
2. **No single place for optimizations.** `ta_ir` today has only one pass
   (`ta_ir_represent` in `src/ir.c`), which inserts box/unbox/drop wrappers
   and performs no folding, dead-code elimination, or type specialization.
   Every optimization either leaks into lowering (`src/lower-tree*.c`) or
   becomes a brittle reverse-engineering matcher over flattened WASM in
   `prepare`.
3. **Bloated WASM output.** Because lowering emits unoptimized glue directly,
   compiled `.wasm` modules contain patterns that hurt both cold compile and
   external WASM JITs: compile-time numeric constants boxed at run time via
   `call value_number`, compile-time handle constants packed with 4-op
   `i64.extend_i32_u` + `i64.or` sequences, 16-argument call-padding words,
   in-loop `module_initialized` TDZ checks, and `Math.imul` global lookups.
4. **Two interpreters in lockstep.** Because `ta_compile_bytecode` only lifts
   patterns it recognizes from stack WASM, `src/interpreter.c` maintains two
   execution engines (`ta_run_bc` and the stack VM `ta_executor_run`) plus a
   stack-materialization bailout bridge (`ta_bc_materialize`).

## Target architecture: one optimized IR, two clean backends

In the target design, lowering stops at a **typed, optimized `ta_ir`** and
branches cleanly into two independent backends:

```text
syntax tree (.js, .ts)
     │  tinyparse + scan + resolve.c (scopes, TS types, shapes, captures)
     ▼
lower-tree*.c ── builds typed ta_ir tree (semantic + scalar nodes)
     │
     ▼
IR Optimizer (runs per function on ta_ir, arena-allocated)
  1. C analysis pass (src/ir-opt.c):
     type/shape/const propagation, branch narrowing, TDZ & capture facts, DCE
  2. Spec-generated rewrite pass (build/ir-rewrite.inc from spec/tinyscript.xml):
     local algebraic folds, box/unbox cancellation, type-driven specialization
  3. Representation pass (ta_ir_represent) + cleanup rewrite
     │
     ├───────────────────────────────┬───────────────────────────────┐
     ▼                               ▼                               ▼
Backend A: Register Bytecode    Backend B: Clean WebAssembly    Shared metadata
  src/emit-bc.c                   src/emit.c + ta_ir_emit         tinyscript.* sections
  IR → ta_bc_op directly          IR → compact .wasm              (ABI, shapes, regexps,
  (zero decode / re-lift)         (imports shared runtime mem)     positions, namespaces)
     │                               │
     ▼                               ▼
Native C11 Register VM          External WASM Host (V8 / Wasmtime)
  ta_run_bc (single VM)           user .wasm ↔ tinyscript-runtime.wasm
  calls freestanding C runtime    (freestanding C runtime compiled to wasm32)
```

### Why two backends

- **Backend A (Register Bytecode)** exists because Tinyscript runs natively
  as an embedded C11 library (Node-API, CPython, Swift, Android, SCXML hosts)
  where there is no external WASM JIT and where hundreds of thousands of
  sessions share one compiled image at ~1 KB/session. Emitting `ta_bc_op`
  directly from `ta_ir` eliminates WASM decode, stack-to-register re-lifting,
  and duplicate stack-VM overhead while keeping register execution fast.
- **Backend B (WebAssembly)** exists for environments that already ship a
  JIT-compiling WASM engine (browsers, Node.js, Workers, Wasmtime) and for
  standard inspection (`tinyscript disassemble`, `wasm-tools`). Feeding
  `emit.c` from the same optimized `ta_ir` removes constant-boxing calls,
  tag-pack noise, and redundant guards so a host WASM JIT can register-allocate
  and inline hot loops directly into host machine code.

### How built-ins fit both backends (and why freestanding C stays)

Tinyscript's runtime (`src/builtin-*.c`, `src/native.c`, `src/object.c`,
`src/property.c`, `src/heap.c`, `src/promise.c`, `src/regexp-vm.c`,
`src/json.c`) is compiled with `-std=c11 -ffreestanding -fno-builtin` with
zero libc and caller-owned linear buffers. That allows one built-in strategy
across both backends:

| Built-in category | Implementation | Native C VM | External WASM host |
|---|---|---|---|
| **Fine-grained per-expression glue** (`value_number`, tag-pack, `Math.imul`, TDZ checks, call pads) | Eliminated in `ta_ir` optimizer | Inline register ops | Inline WASM ops (zero import calls) |
| **Pure-compute / leaf built-ins** (`Math`, `Number`, `BigInt`, `Date`, `URL`, `TypedArray`, `RegExp` VM, `JSON.parse`, `String`, packed `Array` fast paths) | Freestanding C11 (`src/builtin-*.c`) | Direct native C call | Compiled once to `tinyscript-runtime.wasm`, linked WASM↔WASM over shared linear memory (zero JS/FFI crossing; `wasm-ld` can inline hot helpers) |
| **Hot callback-taking built-ins** (`Array.map`/`filter`/`sort`, `Promise` jobs, `async`/generators) | Resumable C state machines (`src/driver.c`) | Same C state machine | Same C state machine compiled to `wasm32` |
| **Cold / spec-heavy reentrant built-ins** (getters, `Proxy` traps, `Symbol.toPrimitive`, `array-visitors`, `Iterator` helpers, `Array.fromAsync`) | AOT-compiled shared read-only bytecode (0 B/session, 0 ms runtime parse) | Runs in `ta_run_bc` | Runs in the same linked runtime |

For external WASM host linking, Backend B (`src/emit.c`) needs one ABI option
beyond today's default: importing linear `memory` and `tinyscript.exception`
from the `tinyscript` runtime module instead of defining private memory and
tag sections inside every compiled user `.wasm` module, so the `wasm32` C
runtime can read string and shape data directly with zero copies.

## The Intermediate Representation (`ta_ir`)

`ta_ir` (`src/ir.h`, `src/ir.c`, generated tables in `build/ir.inc`) is one
flat array of `ta_ir_node` records per function, grown from the top of the
compilation scratch arena and reclaimed as soon as the function finishes
emission. Nodes reference each other by `uint32_t` index (never pointers, so
arena growth cannot invalidate links):

- **Tree links:** `parent`, `first`, `last`, `next` — every analysis, rewrite,
  and emitter pass runs as an explicit loop with zero C stack recursion.
- **Type code (`type`):** `TA_NUMBER` (`f64`), `TA_BOOLEAN` (`i32`), handle
  kinds (`TA_STRING`, `TA_ARRAY`, `TA_RECORD`, `TA_OBJECT`, `TA_FUNCTION`, …;
  all `i32` handles), `TA_DYNAMIC` (NaN-boxed `i64`), `TA_VOID`, or
  `TA_IR_NEVER` (unreachable / always transfers control).
- **Operands:** `bits` (`i32`/`i64`/`f64` constant), `index` (local, global,
  intrinsic, definition, or tag), `target` (structured label node index),
  `opcode` (scalar WASM/IR operator), `variable` (slot type), and `site`
  (1-based throw-site token).

### Two layers of IR nodes in one flat tree

To let type-driven rewrites fire before low-level lowering destroys JS
semantics, `ta_ir` carries both layers in the same flat node array:

1. **Semantic / high-level nodes** (emitted by `lower-tree*.c` and lowered
   during optimization once types and shapes are known):
   - Box/unbox operations (`value_number`, tag-pack sequences, `unbox_number`,
     `unbox_word`) represented cleanly so constant folding and box/unbox
     cancellation match them without scanning raw instruction sequences.
   - As lowering migrates incrementally, semantic JS ops (`ir_add`,
     `ir_get_prop`, `ir_set_prop`, `ir_call`, `ir_global_read`) carry TS
     type and shape predictions from `src/resolve.c` straight into the
     optimizer before lowering to specialized scalar ops, shape loads, or
     dynamic intrinsic fallbacks.
2. **Low-level target-neutral nodes** (already declared in `spec/tinyscript.xml`
   under `/tinyscript/ir/node`): structured control flow (`sequence`, `block`,
   `loop`, `if`, `then`, `else`, `try_table`, `br`, `br_if`, `br_table`,
   `case`, `return`, `throw`, `unreachable`), locals and globals, typed
   constants (`i32_const`, `i64_const`, `f64_const`), scalar `unary`/`binary`
   ops, `load`, `call_intrinsic`, `call_definition`, and `call_indirect`.

Both backends consume the same post-optimization, post-representation tree of
low-level nodes.

## The Optimizer: Analysis + Spec-Generated Rewrite Rules

Optimization runs per function right after `ta_tree_build` (and after leaf
inlining) via a single entry point:

```c
bool ta_ir_optimize(ta_ir *ir, uint32_t *root);
```

Inside `ta_ir_optimize`, two complementary mechanisms run on the function's
`ta_ir`:

### 1. C analysis and control-flow passes (`src/ir-opt.c`)

Dataflow facts that cross statements or structured control flow live in small,
explicit-stack C passes over `ta_ir` (using arena-top scratch reclaimed when
`ta_ir_optimize` returns):

- **Purity & side-effect classification:** distinguishes pure expressions
  (constants, local reads, non-trapping scalar ops, pure box/pack) from
  effectful ops (calls, writes, throws, branches) so rewrites never drop or
  reorder observable side effects.
- **Type, shape, and constant propagation:** tracks per-local known constants
  and proven types across straight-line code and single-definition locals,
  seeding from `resolve.c` TS annotations and shapes. Where a local is
  assigned only once to a constant (or narrow scalar), uses see that constant
  or type directly.
- **TDZ and guard elimination:** tracks module-binding initialization flags
  along dominating paths so repeated `module_initialized` checks inside loops
  collapse to one check before the loop.
- **Dead-code elimination:** trims unreachable trailing siblings after
  `TA_IR_NEVER` nodes (`return`, `throw`, `br`, `unreachable`) and drops pure
  unused values inside `TA_IR_DROP`.

### 2. Spec-generated declarative rewrite rules (`spec/tinyscript.xml` → `build/ir-rewrite.inc`)

Local algebraic, boxing, constant-folding, and type-specialization patterns
are declared in `spec/tinyscript.xml` inside `/tinyscript/ir/rewrites` and
validated by `spec/tinyscript.xsd` and `spec/validate.xq`.

At build time, `spec/ir-rewrite.xsl` transforms those `<rewrite>` entries
using `sxml` into **`build/ir-rewrite.inc`** (included by `src/ir-opt.c`).
The generated code is a single iterative bottom-up C pass (`ta_ir_rewrite_node`)
compiled down to a `switch (node->kind)` with **zero runtime pattern parsing
and zero heap allocation**.

#### Rewrite rule schema (`/tinyscript/ir/rewrites/rewrite`)

Each `<rewrite name="...">` declares:

- **`<about>`**: concise statement of what the rule proves and preserves
  (including IEEE-754 `-0`/`NaN` or side-effect preconditions).
- **`<match>`**: a tree pattern matching the root node's `kind` and optional
  constraints on `opcode`, `intrinsic`, `type`, `value`, `pure="true"`, and
  ordered `<child>` sub-patterns binding metavariables (`bind="x"`, `bind="c"`,
  etc.).
- **`<guard>`** *(optional)*: a named C predicate helper (such as
  `ta_ir_same_bits`, `ta_ir_nonzero_i32`, `ta_ir_f64_is_const`) when a side
  condition cannot be written as a static attribute.
- **`<replace>`**: either a replacement node/tree built from bound variables
  and C fold helpers (`ta_ir_fold_box_number`, `ta_ir_fold_pack_word`,
  `ta_ir_fold_i32_binary`, `ta_ir_fold_f64_binary`), or `<use bind="x"/>` to
  splice an existing child directly in place of the matched subtree.

#### Initial rewrite catalog

The first rule set targets the highest-frequency bloat observed in compiled
programs (`orders.js` and `bench/`):

| Rule | Pattern matched | Replacement | Effect |
|---|---|---|---|
| `fold-box-number-const` | `call_intrinsic(value_number, f64_const(c))` | `i64_const(canonical_nanbox(c))` | Eliminates runtime `value_number` calls for numeric constants (90 in `orders.js`) |
| `fold-pack-word-const` | `binary(i64.or, unary(i64.extend_i32_u, i32_const(k)), i64_const(tag))` | `i64_const(tag \| (u32)k)` | Eliminates 4-op constant handle tag-pack sequences (223 in `orders.js`); removes need for `packs_word` on constants |
| `fold-pack-word-const-comm` | `binary(i64.or, i64_const(tag), unary(i64.extend_i32_u, i32_const(k)))` | `i64_const(tag \| (u32)k)` | Commutative form of constant tag packing |
| `cancel-unbox-box-number` | `call_intrinsic(unbox_number, call_intrinsic(value_number, x: number))` | `x` | Removes redundant number box→unbox round-trips |
| `cancel-box-unbox-number` | `call_intrinsic(value_number, unary(f64.reinterpret_i64, x))` *(when `x` is known canonical number)* | `x` | Removes redundant unbox→box round-trips |
| `cancel-double-eqz` | `unary(i32.eqz, unary(i32.eqz, x: boolean))` | `x` | Eliminates redundant boolean normalization |
| `fold-eqz-const` | `unary(i32.eqz, i32_const(c))` | `i32_const(c == 0)` | Simplifies inverted constant predicates |
| `fold-f64-neg-const` | `unary(f64.neg, f64_const(c))` | `f64_const(-c)` | Folds negated numeric literals (preserving `-0.0`) |
| `fold-i32-binary-const` | `binary(i32_op, i32_const(a), i32_const(b))` | `i32_const(eval(a, b))` | Folds constant `i32` arithmetic/comparisons (guarding div/rem by 0) |
| `fold-i64-eq-const` | `binary(i64.eq / i64.ne, i64_const(a), i64_const(b))` | `i32_const(a == b / a != b)` | Eliminates constant tag checks |
| `fold-f64-binary-const` | `binary(f64_op, f64_const(a), f64_const(b))` | `f64_const(eval(a, b))` | Folds constant floating-point arithmetic (IEEE-754 exact) |
| `fold-if-const-true` | `if(i32_const(c != 0), then(T), else(E))` | `T` (wrapped in `block` if targeted by `br`) | Prunes dead branches exposed by constant folding or type checks |
| `fold-if-const-false` | `if(i32_const(0), then(T), else(E))` | `E` (or empty `sequence` if no `else`) | Prunes dead branches |
| `drop-pure-const` | `drop(i32_const \| i64_const \| f64_const \| local_get)` | empty `sequence` | Eliminates dead pure expressions |
| `local-tee-unused` | `drop(local_tee(L, v))` | `local_set(L, v)` | Eliminates dead tee value |

Because the rewrite pass runs bottom-up to a fixpoint (bounded by a small
iteration cap per node so it is always linear and cannot diverge), chained
rules compose automatically: folding `f64_neg(f64_const(1))` produces
`f64_const(-1)`, which immediately triggers `fold-box-number-const` into a
single `i64_const`, which in turn can trigger `fold-i64-eq-const` and
`fold-if-const-true`.

### 3. Order with `ta_ir_represent`

1. `ta_ir_optimize(ir, &root)` runs **before** `ta_ir_represent(ir)` so
   semantic ops, constant folds, and dead branches simplify first.
2. `ta_ir_represent(ir)` inserts any remaining `box`/`unbox`/`drop`
   conversions required by node edges.
3. A second fast bottom-up pass of `ta_ir_rewrite(ir, &root)` immediately
   folds any `box_number(f64_const)` or `box_handle(i32_const)` fragments
   that `ta_ir_represent` itself just inserted!

That guarantees **zero** runtime `value_number` calls or 4-op constant
tag-packs ever survive to either backend.

## Backend A: Direct Register Bytecode (`src/emit-bc.c`)

Backend A translates an optimized `ta_ir` tree directly into Tinyscript's
8-byte register bytecode (`ta_bc_op` in `src/runtime.h`), bypassing WebAssembly
encoding, decoding, and stack re-lifting.

### How direct emission works

1. **Register layout per function frame:**
   - Slots `0 .. local_count - 1`: function parameters and declared locals
     (identical to `frame->locals[]` today).
   - Slots `local_count .. root_count - 1`: temporary virtual registers
     allocated on a simple bump stack during the bottom-up walk of `ta_ir`
     (reused across sibling statements and released after each expression).
   - Slots `const_base .. frame_width - 1`: immutable constant pool values
     (`double` / `i64` / `i32` constants) loaded once on frame entry or
     referenced via `const_base + idx`, bounded by `TA_MAX_LOCALS`.
2. **Iterative tree-to-register walk (`ta_ir_emit_bc`):**
   - Walks `ta_ir` using an explicit control stack (no C recursion, matching
     `ta_ir_emit`).
   - Each expression node receives a target destination register (coalescing
     `local_set(L, expr)` directly into `dst = L` so `a = b + c` emits one
     `TA_BC_F64_ADD L, b, c` with zero extra `MOV`!).
   - Control flow (`block`, `loop`, `if`/`then`/`else`, `br`, `br_if`,
     `br_table`, `return`) emits `TA_BC_JMP`, `TA_BC_JMP_FALSE`,
     `TA_BC_JMP_TRUE`, fused compare-and-branch (`TA_BC_JMP_F64_CMP`,
     `TA_BC_JMP_I32_CMP`, `TA_BC_JMP_I64_CMP`), and `TA_BC_BR_TABLE` with
     forward jump patching via label target lists.
   - Calls (`call_intrinsic`, `call_definition`, plain dispatch) emit
     `TA_BC_CALL_INTRINSIC`, `TA_BC_CALL_GUEST`, `TA_BC_DISPATCH_CALL`, or
     specialized fused ops (`TA_BC_SHAPE_READ`, `TA_BC_PROPERTY_READ`,
     `TA_BC_PROPERTY_WRITE`, `TA_BC_PROPERTY_HAS`, `TA_BC_CELL_READ`,
     `TA_BC_ARRAY_READ`, `TA_BC_ARRAY_WRITE`, `TA_BC_VALUE_ADD`, …) directly
     from the IR node's `intrinsic` index — **without ever emitting 16-arg
     padding constants or pattern-matching them back out**.
   - Direct-call target indices (which are finalized at program link time
     after `intrinsic_count` is known) are recorded in a small fixup table
     parallel to `program->calls` and patched in one pass during linking.
3. **Image transport (`tinyscript.bc` custom section) and `prepare`:**
   - The compiler serializes Backend A's per-function register streams
     (`bc_ops`, `bc_args`, `constants`, `root_count`, `const_base`, `frame_width`,
     and source-site / handler metadata) into a compact **`tinyscript.bc`**
     section in the image.
   - During the transition while Backend A covers the same function subset as
     `ta_compile_bytecode` (and grows to 100% including `try_table` and
     generators):
     - A function with pre-emitted `tinyscript.bc` records is loaded directly
       by `ta_tinyscript_prepare` (`src/wasm.c`) in one linear validation pass
       — skipping `ta_compile_bytecode` and `ta_prepare_regions` completely.
     - Any function not yet emitted by Backend A (such as `try_table` handlers
       before exception support lands in `emit-bc.c`, or external `.wasm`
       images compiled without `tinyscript.bc`) falls back seamlessly to the
       existing decoder path.
   - Once Backend A handles 100% of functions natively (including `try_table`
     handlers, fuel yields at register PCs, and generator frame saves), the
     WASM code section becomes purely optional (Backend B), and
     `ta_executor_run`, `ta_bc_materialize`, `src/bytecode.c`'s stack
     re-lifter, and `src/prepare.c`'s region matchers can be removed from the
     native VM.

### Backend selection API

To keep the two backends cleanly separated without breaking existing callers:

- `ta_tinyscript_compile_request` gains an explicit backend target field
  (defaulting to `0` so zero-initialized requests keep working):
  - `TA_TINYSCRIPT_TARGET_DEFAULT` (`0`): emits Backend A (`tinyscript.bc`)
    plus Backend B (`.wasm`) during transition so every existing tool
    (`tinyscript disassemble`, WASM validators, fallback paths) works
    unchanged while `prepare` takes the fast direct register-bytecode path.
  - `TA_TINYSCRIPT_TARGET_BYTECODE`: prioritizes direct register bytecode for
    native embedded hosts (smallest prepare time and zero WASM re-lifting).
  - `TA_TINYSCRIPT_TARGET_WASM`: emits clean Backend B `.wasm` only (no
    `tinyscript.bc` section) for external WASM hosts and size-sensitive WASM
    distribution.

## Backend B: Clean WebAssembly (`src/emit.c` + `ta_ir_emit`)

Backend B remains the clean iterative emitter (`ta_ir_emit` in `src/ir.c` +
module writer in `src/emit.c`), now driven by the **optimized `ta_ir`** tree.

- Every optimization from `src/ir-opt.c` and `build/ir-rewrite.inc`
  automatically shrinks and speeds up emitted `.wasm`: no runtime
  `value_number` calls for constants, no 4-op constant tag-packs, pruned dead
  branches, and cleaner control flow.
- `tinyscript compile` / `tinyscript disassemble` can inspect both the
  optimized `.wasm` and the IR (`--dump-ir` / `--target=wasm|bytecode`).
- Next step for external WASM host execution (prototype): add an option in
  `src/emit.c` to import `tinyscript.memory` and `tinyscript.exception` from
  a linked `tinyscript-runtime.wasm` instance rather than defining private
  memory and exception sections inside each user `.wasm` module.

## Phased implementation plan

Each step is self-contained, verified against `cases`, `embedding-test`,
`datamodel`, `tests/ir.c`, and `bench/profiles/orders.js`, and landed
independently:

1. **Documentation** (`docs/ir.md`, `docs/compiler.md`) — lock in this design.
2. **Spec-driven IR rewrite generator** — add `<rewrites>` to
   `spec/tinyscript.xsd`, `spec/validate.xq`, and `spec/tinyscript.xml` (via
   `mise run spec:update`), write `spec/ir-rewrite.xsl` →
   `build/ir-rewrite.inc`, wire into `Makefile`, and test in `tests/ir.c`.
3. **IR optimizer (`src/ir-opt.c`)** — wire `ta_ir_optimize` (C analysis +
   generated `ta_ir_rewrite_node` fixpoint + post-`ta_ir_represent` cleanup)
   into all IR emission sites (`lower-tree.c`, `lower-tree-module.c`,
   `protocol.c`, `spec/ir.xsl` drivers). Verify cleaner `.wasm` output,
   passing tests, and maintained/improved `orders.js` speed.
4. **Type-driven analysis & IR passes** — feed TS annotations, immutable
   captures, constant propagation, and TDZ-check hoisting into `src/ir-opt.c`
   and extend `<rewrites>` in `spec/tinyscript.xml`.
5. **Direct Register Bytecode backend (`src/emit-bc.c`) & backend separation**
   — emit `ta_bc_op` directly from optimized `ta_ir` into `tinyscript.bc`,
   add backend target selection on `ta_tinyscript_compile_request` and CLI,
   load `tinyscript.bc` directly in `ta_tinyscript_prepare` skipping
   `ta_compile_bytecode` / `ta_prepare_regions`, and verify cold compile,
   warm speed, and full conformance.
6. **Take stock & benchmark** — compare `orders.js` (`once`, `repeated`,
   `sessions`), `bench` (18/18 vs QuickJS-ng), WASM size/WAT quality, and
   prepare time, then decide on next steps (100% `emit-bc.c` coverage to
   retire `ta_executor_run`, AOT precompiled `array-visitors`, and the
   `wasm32` runtime linking prototype).
