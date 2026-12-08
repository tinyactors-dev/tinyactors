# The intermediate representation, optimizer, and dual backends

Tinyscript compiles strict JavaScript and erasable TypeScript through one
typed, optimized mid-level intermediate representation (`ta_ir`) into **two
independent backends**:

- **Backend A — Register Bytecode (`src/emit-bc.c` → `ta_run_bc`):** the
  blessed internal execution engine for Tinyscript's freestanding C11 runtime.
  It runs with zero JIT everywhere—servers, CLI, Node-API, CPython, Swift/iOS,
  Android, SCXML hosts, and browsers via `@tinyactors/wasm`—while preserving
  exact fuel `YIELD`, resumable host `EFFECT`s, generators, and ~1 KB session
  parking.
- **Backend B — Standard WebAssembly (`src/emit.c`):** the portable
  compilation and interchange target for external JIT-compiling WebAssembly
  hosts (browsers, Node.js, Workers, Wasmtime), standard inspection tools
  (`tinyscript disassemble`, `wasm-tools`), and optional build-time AOT
  compilation for non-suspending compute modules. WebAssembly is **not** the
  internal ISA of Tinyscript's own interpreter.

Read [`docs/compiler.md`](compiler.md) first for the front end (parsing,
scanning, name resolution, object shapes, and lowering from the syntax tree).

## Architecture: one optimized IR, two clean backends

Lowering stops at a **typed, optimized `ta_ir`** and forks into two
independent emitters:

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
  (blessed embedded VM ISA)       (external WASM host / AOT)       positions, namespaces)
     │                               │
     ▼                               ▼
Native C11 Register VM          External WASM Host (V8 / Wasmtime)
  ta_run_bc + native C drivers    user .wasm ↔ tinyscript-runtime.wasm
  (zero JIT; runs everywhere)     (own suspension & GC-root ABI)
```

### Why two backends (and why WebAssembly is not the internal VM ISA)

- **Backend A (Register Bytecode)** is the primary runtime engine. An
  embedded JS/TS interpreter needs domain-specific superinstructions
  (`SHAPE_READ`, `PROP_READ`, `VAL_ADD`, `PACK_WORD`, `DISPATCH_CALL`,
  `JMP_I32_CMP`) over flat 8-byte register ops (`ta_bc_op`) rather than a
  low-level stack machine. Emitting `ta_bc_op` directly from optimized `ta_ir`
  eliminates the WASM encode→decode→re-lift round-trip, avoids per-op stack
  traffic and import-call overhead, needs zero JIT (so it runs on iOS and
  locked-down hosts), and beats QuickJS-ng on warm execution while keeping
  session parking around 1 KB.
- **Backend B (WebAssembly)** serves environments that already ship a
  battle-tested JIT-compiling WebAssembly engine (browsers, Node.js, Workers,
  Wasmtime), standard inspection tooling, and build-time AOT (`wasm2c` /
  Cranelift) for bundled, non-suspending compute modules. Driving `emit.c`
  from the same optimized `ta_ir` strips out constant-boxing calls, tag-pack
  noise, and redundant guards so host WASM JITs compile hot loops cleanly into
  native machine code without Tinyscript maintaining a custom JIT.

### How built-ins fit both backends (and why freestanding C stays)

Tinyscript's runtime (`src/builtin-*.c`, `src/native.c`, `src/object.c`,
`src/property.c`, `src/heap.c`, `src/promise.c`, `src/regexp-vm.c`,
`src/json.c`) is freestanding C11 (`-std=c11 -ffreestanding -fno-builtin`, zero
libc, caller-owned buffers). Native C code never calls arbitrary guest code
synchronously (`d-native-reentry`): a C stack frame below a guest frame would
break mid-call fuel `YIELD`, host `EFFECT` suspension, `ta_park`, and moving
GC (`d-heap-moves`). Instead, built-ins split cleanly across four layers:

| Built-in category | Implementation | Backend A (Native C11 VM) | Backend B (External WASM host) |
|---|---|---|---|
| **Per-expression glue** (`value_number`, tag-pack, `Math.imul`, TDZ checks, call pads) | Eliminated in `ta_ir` optimizer | Inline register ops | Inline WASM ops (zero import calls) |
| **Pure-compute / leaf built-ins** (`Math`, `Number`, `BigInt`, `Date`, `URL`, `TypedArray`, `RegExp` VM, `JSON.parse`, `String`, packed `Array` fast paths) | Freestanding C11 (`src/builtin-*.c`) | Direct native C call | Compiled once to `tinyscript-runtime.wasm`, linked WASM↔WASM over shared linear memory |
| **Hot callback-taking built-ins** (`Array.map`/`filter`/`reduce`/`sort`, `TypedArray` callbacks, `Promise` jobs, `async`/generators, `URLSearchParams.forEach`) | Resumable C state machines (`src/driver.c`, [`docs/native-drivers.md`](native-drivers.md)) + transactional fast paths (`ta_visit_fast` for loop-free `fast_entry` callbacks with undo rollback) | Runs on `ta_run_bc`'s explicit `ta_frame` stack (fuel-, effect-, park-, and GC-safe) | Requires the external WASM host's own ABI: WASM `try_table` + `call_indirect` driver runner, shadow GC root stack, and an explicit suspension policy (run-to-completion / JSPI for async effects, or Asyncify / IR state-machine lowering for generators/`YIELD`/`ta_park`) |
| **Cold / spec-heavy reentrant built-ins** (exotic receivers, `Proxy` traps, `Symbol.toPrimitive` fallbacks, rare set/collection helpers) | Guest bytecode (shared/precompiled read-only library image so cold code costs 0 B/session and 0 ms runtime parse) | Runs in `ta_run_bc` | Emitted via Backend B or runs under the linked runtime's chosen ABI |

Compiling C built-ins to WebAssembly and interpreting them inside Tinyscript's
own interpreter is explicitly rejected (`d-dual-backends`): it slows hot C
runtime paths by an order of magnitude (and causes double interpretation inside
`@tinyactors/wasm`), triggers `memory_writable = true` (+64 KiB per session for
clang's linear-memory `__stack_pointer` shadow stack), and still leaves spilled
handles and compacted heap pointers untraced across callbacks.

External WebAssembly host linking is tracked as its own work packet
(`p4-wasm-host`), which settles the shared `memory` / `tinyscript.exception`
import ABI, shadow GC rooting across `call_indirect`, and the target's
suspension policy before productionizing Backend B on V8/Wasmtime.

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
| `fold-int32-const` | `call_intrinsic(number_int32, f64_const(c))`, `c` an integer in the int32 range | `i32_const(c)` | `Math.imul(x, 16777619)` and bitwise operations with a constant convert it at compile time |
| `fold-pack-word-const` | `binary(i64.or, unary(i64.extend_i32_u, i32_const(k)), i64_const(tag))` | `i64_const(tag \| (u32)k)` | Eliminates 4-op constant handle tag-pack sequences (223 in `orders.js`); removes need for `packs_word` on constants |
| `fold-pack-word-const-comm` | `binary(i64.or, i64_const(tag), unary(i64.extend_i32_u, i32_const(k)))` | `i64_const(tag \| (u32)k)` | Commutative form of constant tag packing |
| `cancel-unbox-box-number` | `call_intrinsic(unbox_number, call_intrinsic(value_number, x: number))` | `x` | Removes redundant number box→unbox round-trips |
| `cancel-box-unbox-number` | `call_intrinsic(value_number, unary(f64.reinterpret_i64, x))` *(when `x` is known canonical number)* | `x` | Removes redundant unbox→box round-trips |
| `invert-eqz-compare` | `unary(i32.eqz, binary(cmp, a, b))` for an equality or an integer ordering | `binary(inverse(cmp), a, b)` | One node fewer; a branch on it is a fused compare-and-branch (f64 orderings stay: NaN) |
| `cancel-double-eqz` | `unary(i32.eqz, unary(i32.eqz, x: boolean))` | `x` | Eliminates redundant boolean normalization |
| `fold-unary-const` | `unary(f64.reinterpret_i64 / i32.wrap_i64, i64_const(k))`, `unary(i64.extend_i32_u / _s, i32_const(k))` | the constant of the result's bits | Folds unbox and extend steps of constants |
| `fold-binary-identity` | `binary(op, x, c)` or `binary(op, c, x)` with `c` op's identity, `x` of op's type | `x` | `x * 1`, `x - +0`, `x + -0` (f64; `x + +0` stays for `-0`), `x + 0`, `x \| 0`, `x ^ 0`, `x & -1`, `x * 1`, shifts by 0 (i32, i64) |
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
4. For a function's own tree, `ta_ir_share_boxes(ir, root)` then boxes a
   number local once per write: a second `value_number(local_get L)`
   while the first still holds reads it from a temporary the first one
   tees (up to 16 temporaries; a loop or `try_table` entry and the end of
   every block, loop and `if` forget what was boxed).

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
     A suspended generator's frame keeps slots `0 .. suspended_width - 1`:
     its locals and the temporaries live at any of its suspension points
     (a start, `yield`, `yield*` or an async start); its resume clears the rest.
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
     (`bc_ops`, `bc_args`, `constants`, `root_count`, `suspended_width`, `const_base`, `frame_width`,
     and source-site / handler metadata) into a compact **`tinyscript.bc`**
     section in the image.
   - Backend A emits every function, including `try_table` handlers, fuel
     yields at register PCs and generator frame saves. `ta_tinyscript_program_open`
     (`src/wasm.c`) loads each function's `tinyscript.bc` records in one
     linear validation pass, and `ta_run_bc` runs them.
   - A function without `tinyscript.bc` code does not run on the native VM
     (`TA_TINYSCRIPT_UNSUPPORTED`): nothing translates WebAssembly into register
     code.

### Backend selection API

To keep the two backends cleanly separated without breaking existing callers:

- `ta_tinyscript_compile_request` gains an explicit backend target field
  (defaulting to `0` so zero-initialized requests keep working):
  - `TA_TINYSCRIPT_TARGET_DEFAULT` (`0`) and `TA_TINYSCRIPT_TARGET_BYTECODE`:
    emit Backend A (`tinyscript.bc`) for the native VM. A function whose
    register code is written gets a stub WebAssembly body (`unreachable`):
    the compiler only records the calls its tree makes
    (`ta_ir_record_calls`), so the program's call graph, imports and
    visitors are what Backend B would give it. Every other function, and
    the drivers prepare reads as patterns, keep a real WebAssembly body.
    `prepare` never decodes a register-code function's body, and refuses
    with `TA_TINYSCRIPT_LIMIT` when it cannot load the register code of a
    function whose body is a stub. `tinyscript disassemble` shows a
    function that runs on register code as that code: its constants by
    register, its catches, and each instruction's fields with a jump's
    target. Compile with `--target wasm` to read Backend B: `tinyscript
    disassemble` lists a `--target wasm` module's WebAssembly bodies.
  - `TA_TINYSCRIPT_TARGET_WASM`: emits Backend B `.wasm` for an external
    WebAssembly host linked with `tinyscript-runtime.wasm`
    ([wasm-host.md](wasm-host.md)), with `tinyscript.bc` for its suspending
    functions and for `tinyscript run`.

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

## Roadmap and work packets

The dual-backend architecture is tracked directly in `spec/tinyscript.xml`'s
`<plan>` (`d-dual-backends`):

1. **Foundation (landed):** `docs/ir.md`, `spec/ir-rewrite.xsl` →
   `build/ir-rewrite.inc`, `src/ir-opt.c` (`ta_ir_optimize`, constant
   propagation, dominated TDZ elimination, dead-branch folding), direct
   register bytecode emission (`src/emit-bc.c` → `tinyscript.bc` /
   `tinyscript.bc-positions`), `ta_tinyscript_target` selection, and direct
   prepare loading (`ta_load_bc_section`).
2. **`p2-bytecode-backend` — 100% Backend A coverage and single-VM retirement
   (landed):** `src/emit-bc.c` covers `try_table` exception handlers,
   `call_indirect`, linear-memory loads and generators/async; native drivers
   and `linked.c`'s module bridge resume in `ta_run_bc`; the WASM-to-register
   re-lifter, the prepare-time register blocks and the mixed register/stack
   transitions are gone, and the stack machine runs only images without
   register code.
3. **Reentrant built-ins in precompiled bytecode (landed):** every built-in
   that calls back into guest code (the Array and `%TypedArray%` callback
   methods, sorting, iteration, `JSON`'s reviver and replacer, the RegExp
   protocol, Proxy's internal methods, promises' combinators, the Web
   platform's listeners) is strict TypeScript under `builtins/*.ts`, which
   `tools/compile-builtins.c` lowers through this IR and Backend A at build
   time into `static const ta_builtins_module`. Natives keep their plain
   fast paths in C (`ta_visit_fast` in `src/visit-fast.c` for pure
   callbacks over dense arrays) and enter the bytecode with
   `ta_call_builtin_bc`; `src/driver.c` keeps only the scheduler's kinds
   (jobs, resolve, async, await, async generators and replay).
4. **`p4-compiler-refactor` — IR optimization & typehint specialization:**
   expand `src/ir-opt.c` and `<rewrites>` with semantic JS IR nodes, guarded
   unboxed shape/array specialization, loop-invariant hoisting, and
   non-padded calling conventions.
5. **`p4-wasm-host` — external WASM host ABI & prototype:** add shared
   `memory` / `tinyscript.exception` import mode to `src/emit.c`, compile the
   freestanding C11 runtime to `tinyscript-runtime.wasm`, and settle the
   external WASM host ABI (shadow GC root stack, WASM `try_table` +
   `call_indirect` driver runner, and suspension policy).
