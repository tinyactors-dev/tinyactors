# The machine representation, optimizer, and backends

`ta_ir` is the compiler's typed, arena-backed machine representation. Source
functions, module initialization, dispatchers and generated adapters all use
its assembler. [`machine.md`](machine.md) defines their common contract;
[`compiler.md`](compiler.md) explains the front end and source-language
lowering. This document describes the representation and its implementation.

## One machine, two independent targets

The assembler names definitions, imports, globals and labels symbolically.
It does not assign WebAssembly indices or physical bytecode registers.
`ta_ir_prepare` converts and verifies the tree before `ta_ir_emit_code`
selects exactly one backend:

- **Register bytecode** (`src/emit-bc.c`) writes native `.tsb` for
  `ta_run_bc`, the freestanding C11 interpreter. It needs no WebAssembly
  envelope or decoder, and no JIT.
- **WebAssembly** (`src/ir-wasm.c`, `src/emit.c`) writes a standard module
  for an actual WebAssembly engine. Guest code, including suspending code,
  runs as compiled WebAssembly, not a bytecode sidecar. The CLI uses
  Wasmtime; external hosts can instantiate split or merged modules.

Both targets use the same runtime semantics and TypeScript built-ins.
Leaf runtime operations stay C (compiled to WebAssembly for that target).
Callback-taking built-ins in `builtins/*.ts` compile for the selected
target; the native VM enters `ta_builtins_module`, while the WebAssembly
runtime enters compiled guest code through its call bridge. The native
scheduler's resumable drivers are described in
[`native-drivers.md`](native-drivers.md); the external runtime's roots,
continuations and host callbacks are described in [`wasm-host.md`](wasm-host.md).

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
  `opcode` (generated machine operation), `variable` (slot type), and `site`
  (1-based throw-site token).

### Generated operations and symbolic control flow

`spec/ir.xsl` generates the node kinds, builders, fragments, child rules and
scalar operation tables in `build/ir.inc`. Nodes include structured control
flow (`sequence`, `block`, `loop`, `if`, `try_table`, branches, returns and
throws), local/global access, constants, scalar `unary`/`binary` operations,
loads and calls. JavaScript property access and dynamic arithmetic are
expressed through intrinsic calls and fragments, not a separate implemented
layer of `ir_add` or `ir_get_prop` nodes.

Scalar operations use generated `TA_IR_OP_*` identities, with input/result
types and diagnostic names in `ta_ir_opcodes`. These identities are not
WebAssembly instruction encodings. The generated backend code maps them to
instruction bytes where necessary; WebAssembly recipes are selected through
`TA_IR_WASM_TABLES` and `TA_IR_BACKEND_CODES` in `src/ir-wasm.h`. The assembler
and verifier do not run those recipes. Some source-operator tables still use
legacy instruction codes, translated at that boundary by generated helpers.

A direct call's definition index is separate from its eventual imports-first
function index. A branch names an enclosing label node; the bytecode backend
patches register instruction targets, and the WebAssembly backend computes
branch depths.

A plain known-count dynamic call contains the receiver, callee and only the
supplied arguments. Their count is semantic, not the runtime's fixed frame width.
Bytecode selection records the supplied count and padding in `TA_BC_DISPATCH_CALL`.
WebAssembly selection adds the count operand. For zero to three supplied
arguments, when the full frame would need padding, it targets a shared
adapter for that count. The linker builds only adapters named by surviving
call fixups. Each adapter passes ordinary native callees the narrow frame
and widens it for the general dispatcher, including special RegExp hooks.
Other counts use the full frame directly.
A call of a stable captured callee by its name (see
[compiler.md](compiler.md#stable-captured-callees)) has the same operands, but its
target names the closure its binding holds instead of the dispatch. Bytecode
selection makes the same `TA_BC_DISPATCH_CALL`. WebAssembly selection adds that
closure's table slot after the arguments and calls the closure adapter for the
supplied count. The adapter pads the frame and calls the slot's generic entry
through the function table, so the runtime does not look up the callee's slot.
The linker builds only the adapters named by surviving call fixups.
Spread calls with a runtime count use an explicit frame-form call instead.
The distinct named-initializer form carries a hidden naming key after the
receiver and callee: the key occupies a runtime lane but the supplied argument
count is zero. These forms do not require lowering to choose a backend.

Preparation's verification walk, `ta_ir_check` in `src/ir-check.c`, derives
symbolic dispatch and construction needs from the validated tree. Common
emission (`ta_ir_emit_code`) publishes those facts to the program only when
the selected backend succeeds; selectors do not derive them. `ta_build_dispatch`
combines them with descriptor, closure and generator requirements to build
generic entries and drivers. Linking then resolves call fixups to final targets;
it does not infer requirements from code bytes. Emission rollback restores
the published needs along with the discarded code.

Source sites stay on machine operations until selection records their
function-local ordinals: instruction ordinals for ordinary WebAssembly,
selected-leaf ordinals for continuation bodies, and register PCs for bytecode.
Synthetic padding and count instructions retain ordinal slots within a
continuation call leaf, before the call's site. Continuation ordinals are not
plan indices or counts of the final rewritten instructions. Counters continue
across body pieces and rewind with emission rollback. `src/compiler.c` resolves
source offsets to lines and columns and serializes the position sections;
it does not decode bodies to recover ordinals.

## Preparation and verification

`ta_ir_prepare(ir, &root, optimize)` in `src/ir-check.c` is the common preparation
path for source functions, module pieces and generated adapters:

1. With optimization enabled, run `ta_ir_optimize`.
2. Run `ta_ir_represent` to insert conversions required by the child edges.
3. With optimization enabled, run cleanup rewrites and `ta_ir_share_boxes`.
4. Validate the tree and derive symbolic needs with `ta_ir_check` before emission.

With `optimize = false`, steps 2 and 4 still run. Constant folding,
specialization and expression sharing are not needed to make valid code.

`src/ir-check.c` implements preparation, representation conversion and
independent verification. `ta_ir_verify` uses the same validation walk without
publishing needs or trusting cached validity. It checks reachable-tree topology,
parent/child links and child counts, scalar operand/result representations,
intrinsic and known definition signatures, function-local types when available, returns,
value-producing joins and symbolic branch targets. Labels must enclose the
branch and be open at its position. Non-fallthrough values use `TA_IR_NEVER`.
This is verification of the compiler's machine tree; each image loader or
WebAssembly engine still validates the emitted target separately.

## The Optimizer: Analysis + Spec-Generated Rewrite Rules

When enabled by `ta_ir_prepare`, optimization runs after `ta_tree_build`
and leaf inlining through:

```c
bool ta_ir_optimize(ta_ir *ir, uint32_t *root);
```

Inside `ta_ir_optimize`, two complementary mechanisms run on the function's
`ta_ir`:

### 1. C analysis and control-flow passes (`src/ir-opt.c`)

Dataflow facts that cross statements or structured control flow live in
iterative C passes over `ta_ir`. The shared execution graph borrows arena
scratch and reclaims it when each analysis finishes:

- **Purity & side-effect classification:** distinguishes pure expressions
  (constants, local reads, non-trapping scalar ops, pure box/pack) from
  effectful ops (calls, writes, throws, branches) so rewrites never drop or
  reorder observable side effects.
- **Capture sinking:** delays an entry lookup of a constant-index closure
  cell handle until the first statement that needs it, inside an arm when
  all uses are there, but outside every enclosing loop. Unused lookups are
  removed. The callee parameter roots the closure and its cells; only the
  immutable handle lookup moves, never a mutable cell read or write, an
  allocation or a TDZ check. Reassigned handle locals or callee parameters
  prevent the move, and forwarding a cell to a nested closure counts as a use.
- **Capture values:** runs before capture sinking. When every use of an
  entry lookup's handle is a `cell_read` outside any loop, the lookup is
  removed and each read becomes `closure_value(callee, index)`: one
  operation that finds the cell and reads it where the code read it, and
  throws the same `ReferenceError` for an uninitialized binding. A
  closure's cells never change once it is made, so the cell found at each
  read is the one the entry would have found. A handle used any other way
  (written through, captured again by a nested closure), or read in a
  loop, keeps its lookup. The pass reserves the index constants it adds
  (`ta_ir_reserve`) before it changes anything, so a workspace too short
  for them leaves the tree as it was and capture sinking still runs.
- **Constant propagation:** tracks known local constants so reads can use
  those constants directly. Types and shape predictions supplied by lowering
  also enable local rewrite rules; this is not a general interprocedural
  type-and-shape dataflow solver.
- **Private literals:** replaces own fields and dense array elements with
  locals when every use is known. If lowering reused a slot, the compiler
  checks which stores reach each read. Initializers still run once in source
  order. Object assignments yield the value they store. A private array's
  length is constant. A loop that starts at zero, tests against that length
  and increments by one after the body can select elements from locals.
  If all rows share a literal layout and only their own fields are read,
  `rows[i].price` selects among the price locals directly. Holes, array
  writes, unproven bounds and escaping references keep the array ordinary.
- **Flow-sensitive scalar refinement:** tracks the current scalar types of
  source locals, parameters and field temporaries across branches, loops,
  assignments and exception paths. A proven scalar can pass an explicit
  assertion without boxing and checking it again. Other paths still trap
  on a mismatch. The facts select scalar operations: proven numbers use
  numeric arithmetic and equality, proven strings use string concatenation,
  equality, truth tests and `.length`, and proven booleans use boolean
  truth and equality. A private local whose every reachable write and read
  holds one scalar (Number, String or Boolean) keeps that scalar's
  representation; the representation pass boxes it at any dynamic use, and
  a path that can write another type keeps it tagged. Parameters keep the
  calling convention their callers were lowered with, while reads of them
  carry the same flow facts. The final rewrite turns numeric `typeof` tests
  into tag comparisons after the analysis has used them to narrow the type.
- **TDZ and guard elimination:** tracks module-binding initialization flags
  along dominating paths so repeated `module_initialized` checks inside loops
  collapse to one check before the loop.
- **Dead-code elimination:** trims unreachable trailing siblings after
  `TA_IR_NEVER` nodes (`return`, `throw`, `br`, `unreachable`) and drops pure
  unused values inside `TA_IR_DROP`. Whole-function trees also remove dead
  local stores using fixed-point liveness, including stores overwritten on
  every successor path. An unused store retains effectful or trapping RHS
  evaluation under a `drop`; an unused tee retains its value and exact type.
  Stores that still imply a representation conversion are kept. The compiler
  repeats dead-store elimination when it introduces field temporaries.
  Fallthrough simplification and loop rotation run
  before the final rewrite.

### Shared execution graph and local liveness

Private graph helpers in `src/ir-opt.c` provide backend-neutral control flow
over the linked tree for dead-store analysis and final continuation planning.
Each node has an entry point and an operation point: operands execute before
their operation, so a local write kills its old value only after its RHS.
An additional point per node supports shared exception dispatch for
`try_table`. The graph includes:

- Sequential evaluation and both `if` arms, with no fallthrough from a
  `then` into its `else`.
- Symbolic label exits, conditional branches, every `br_table` target
  including its default, and loop backedges to the loop's entry.
- Terminal returns and traps. Explicit throws select the innermost handler
  with the matching tag. Intrinsic, definition and indirect calls have both
  normal and exception successors; unknown call tags conservatively reach
  enclosing handlers through shared dispatch points. Traps do not catch.
- Suspension as a call whose normal successor resumes execution. All
  suspension intrinsics are covered without a separate list. Lowering's
  resume-kind tests, throws, returns and finally bodies supply abrupt-resume
  paths in the same graph.

Reachability is computed from the root's entry. Local liveness propagates
backwards from reachable reads through predecessor edges, stopping at writes
to that local. A worklist reaches a fixed point even across loop backedges;
there is no iteration limit. Reads are indexed by local once. Each local's
propagation starts at its read list and uses a generation stamp to visit each
live point at most once, without clearing or scanning the whole graph between
locals. Reaching a write marks that store live; reaching a call marks the
local live across calls. Neither result needs a separate per-local tree scan.

For `N` node-array entries, `E` edges, and `L` local slots, scratch is
`O(N + E + L)`, not nodes multiplied by locals. Analysis time is
`O(N + E + L + P + H)`: `P` is the total number of predecessor edges examined
over all locals' live regions, and `H` is the enclosing-handler lookup work
for explicit tagged throws during graph construction. Worst-case `P` is
`O(L * E)`; sparse short-lived locals do not pay that whole-graph cost.
There is no repeated dead-store/graph-rebuild loop over dependency layers.

The graph borrows the arena's main gap, never overflow blocks or a fixed-depth
traversal stack. Dead-store elimination finishes its queries before its
allocation-free rewrites and releases its graph; short scratch simply declines
that optimization. Preparation can then change the tree. Continuation planning
builds one new graph of the final verified tree and shares it with optional
frame liveness. All graph queries finish before plan compaction overwrites the
borrowed storage; the earlier DSE graph is never reused.

### Machine continuation plans

```c
typedef struct {
    ta_continuation_plan *plan;
    ta_frame_live *live;
} ta_ir_continuation_outputs;

bool ta_ir_continuations(ta_ir *ir, uint32_t root,
    ta_ir_continuation_outputs *outputs);
```

`outputs->plan` is required. Optional `outputs->live` supplies a record whose
`count` equals parameters plus locals, with that many zeroed trailing bytes.
The shared graph marks their union live across **any reachable call**, including
suspensions and exceptional successors. Unavailable facts return
`outputs->live == NULL`, allowing a conservative frame layout without declining
the plan. Module pieces and generated adapters without a whole-function tree
use that fallback.

The planner flattens the final prepared machine tree into a backend-neutral
`ta_continuation_plan`. Steps retain symbolic operation kinds, node and
operand indices, machine argument and result types,
and the operand height before each operation. They contain no physical
registers, WebAssembly instruction bytes, import indices or backend types.
Consumers convert machine types to their own lanes and select instructions
while the tree still exists.

The plan contains operational steps only: structured blocks, loops,
sequences, arms, cases and try regions become destinations rather than
instructions. An `if` branches to its false destination, and a synthetic
void `br` skips the alternative after a completing consequent. Label edges
give the destination, retained operand prefix and optional result; loop
backedges retain the loop's entry prefix with no result. Table branches
include their default. Catch destinations give the depth where the caught
payload lands. Explicit tagged throws select a matching enclosing handler;
ordinary operations retain the innermost handler context.

Reachability comes from the shared execution graph. Unreachable operations
are omitted before stack effects are applied, including unreachable operands
after transfers; empty and nested joins still resolve to the correct next
step. Leaders include entry, branch and catch destinations, and the step
after a suspension or control transfer. A target equal to the step count
continues into the next fragment or the body's implicit return. The planner
does not insert an implicit return. Each fragment begins with empty operands;
only the final fragment may leave a result.

The suspension operations are `generator_start`, `async_start`,
`generator_yield`, `generator_delegate` and `generator_return`. They retain
their ordinary call arguments and result. The resumed result replaces the
arguments at `height - pops`; operands already evaluated below that depth
remain live, so a suspension inside another operation's arguments never
requires reevaluating them.

Traversal and graph scratch are linear in the node array and use no recursive
C calls or fixed nesting limit. On success, the compact plan and its argument
and branch arrays remain at the arena's bottom and survive releasing the
tree at its top; temporary storage is released. On failure, arena bounds,
outputs and the tree are unchanged. A short main-arena gap returns false
without allocating overflow blocks. The suspending-body emitter requires a
plan and reports its workspace failure as `LIMIT`, never as a fallback to
encoded control-flow analysis.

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
- **`<replace>`**: either a replacement node/tree built from bound variables
  and C fold helpers (`ta_ir_fold_box_number`, `ta_ir_fold_pack_word`,
  `ta_ir_fold_i32_binary`, `ta_ir_fold_f64_binary`), or `<use bind="x"/>` to
  splice an existing child directly in place of the matched subtree.

#### Representative rewrite catalog

These rules target repeated boxing and scalar work. Counts from `orders.js`
below describe the original motivating example, not a current benchmark gate.
Scalar names such as `i64.or` denote machine operations, not encoded bytes.

| Rule | Pattern matched | Replacement | Effect |
|---|---|---|---|
| `fold-box-number-const` | `call_intrinsic(value_number, f64_const(c))` | `i64_const(canonical_nanbox(c))` | Eliminates runtime `value_number` calls for numeric constants (90 in `orders.js`) |
| `fold-int32-const` | `call_intrinsic(number_int32, f64_const(c))`, `c` an integer in the int32 range | `i32_const(c)` | `Math.imul(x, 16777619)` and bitwise operations with a constant convert it at compile time |
| `fold-pack-word-const` | `binary(i64.or, unary(i64.extend_i32_u, i32_const(k)), i64_const(tag))` | `i64_const(tag \| (u32)k)` | Eliminates 4-op constant handle tag-pack sequences (223 in `orders.js`); removes need for `packs_word` on constants |
| `fold-pack-word-const-comm` | `binary(i64.or, i64_const(tag), unary(i64.extend_i32_u, i32_const(k)))` | `i64_const(tag \| (u32)k)` | Commutative form of constant tag packing |
| `cancel-unbox-box-number` | `call_intrinsic(unbox_number, call_intrinsic(value_number, x: number))` | `x` | Removes redundant number box→unbox round-trips |
| `invert-eqz-compare` | `unary(i32.eqz, binary(cmp, a, b))` for an equality or an integer ordering | `binary(inverse(cmp), a, b)` | One node fewer; a branch on it is a fused compare-and-branch (f64 orderings stay: NaN) |
| `cancel-double-eqz` | `unary(i32.eqz, unary(i32.eqz, x: boolean))` | `x` | Eliminates redundant boolean normalization |
| `fold-unary-const` | `unary(f64.reinterpret_i64 / i32.wrap_i64, i64_const(k))`, `unary(i64.extend_i32_u / _s, i32_const(k))` | the constant of the result's bits | Folds unbox and extend steps of constants |
| `fold-binary-identity` | `binary(op, x, c)` or `binary(op, c, x)` with `c` op's identity, `x` of op's type | `x` | `x * 1`, `x - +0`, `x + -0` (f64; `x + +0` stays for `-0`), `x + 0`, `x \| 0`, `x ^ 0`, `x & -1`, `x * 1`, shifts by 0 (i32, i64) |
| `fold-eqz-const` | `unary(i32.eqz, i32_const(c))` | `i32_const(c == 0)` | Simplifies inverted constant predicates |
| `fold-f64-neg-const` | `unary(f64.neg, f64_const(c))` | `f64_const(-c)` | Folds negated numeric literals (preserving `-0.0`) |
| `fold-i32-binary-const` | `binary(i32_op, i32_const(a), i32_const(b))` | `i32_const(eval(a, b))` | Folds constant `i32` arithmetic/comparisons (guarding div/rem by 0) |
| `fold-i64-binary-const` | `binary(i64_op, i64_const(a), i64_const(b))` | constant equality or bitwise result | Eliminates constant tag checks and bitwise work |
| `fold-f64-binary-const` | `binary(f64_op, f64_const(a), f64_const(b))` | `f64_const(eval(a, b))` | Folds constant floating-point arithmetic (IEEE-754 exact) |
| `fold-if-const-else` | `if(i32_const(c), then(T), else(E))` | the taken arm when no branch targets the `if` | Prunes dead branches exposed by constant folding or type checks |
| `fold-if-const-then` | void `if(i32_const(c), then(T))` | `T` or an empty `sequence` | Removes a constant conditional without an `else` |
| `drop-pure-const` | `drop(i32_const \| i64_const \| f64_const \| local_get)` | empty `sequence` | Eliminates dead pure expressions |
| `local-tee-dropped` | `drop(local_tee(L, v))` | `local_set(L, v)` | Eliminates dead tee value |

The rewrite pass runs bottom-up with a bounded iteration count per node.
Chained rules compose: folding `f64_neg(f64_const(1))` produces
`f64_const(-1)`, which immediately triggers `fold-box-number-const` into a
single `i64_const`, which in turn can trigger `fold-i64-binary-const` and
constant-conditional folding.

### Expression sharing after representation

In the [preparation order](#preparation-and-verification), cleanup rewrites
fold constant boxes introduced by representation conversion. For a function's
own tree, `ta_ir_share_boxes` then reuses small pure expressions, including
boxes, unboxes, scalar arithmetic and `typeof`, through temporaries within
dominating scopes. `typeof` reads only its operand's tag, not mutable object
state; its operand must itself be shareable, so getter and call evaluations
are not shared. Writes invalidate expressions that read the changed local;
control flow limits which facts can be reused. This is bounded expression sharing,
not a claim that full GVN, LICM or liveness-driven register allocation runs.
With optimization disabled, the conversions remain valid even when unfolded.

## Backend A: Direct Register Bytecode (`src/emit-bc.c`)

Backend A translates a verified `ta_ir` tree directly into Tinyscript's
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
     `TA_BC_JMP_I32_CMP`, `TA_BC_JMP_I64_CMP`) and, for a `br_table`, a
     comparison per case up to `TA_BC_COMPARED_CASES` (32) cases and a
     `TA_BC_JMP_TABLE` past them, with forward jump patching via label
     target lists.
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
3. **Native image transport and preparation:**
   - The compiler serializes Backend A's per-function register streams
     (`bc_ops`, `bc_args`, `constants`, `root_count`, `suspended_width`, `const_base`, `frame_width`,
     and source-site / handler metadata) into a compact **`tinyscript.bc`**
     metadata record in the native `.tsb` image, with no WebAssembly body
     or custom-section envelope. See [`native-image.md`](native-image.md)
     for the layout and loader checks.
   - Backend A emits every function, including `try_table` handlers, fuel
     yields at register PCs and generator frame saves. `ta_tinyscript_program_open`
     (`src/prepare.c`) delegates the native declarations and each function's
     `tinyscript.bc` records to `src/load-bc.c` for one linear validation
     pass, and `ta_run_bc` runs them.
   - Every native definition must have register code. Missing code is an
     invalid image, not a request to translate WebAssembly or choose a
     second interpreter.

### Backend selection API

`ta_tinyscript_compile_request.target` selects the whole program:

- `TA_TINYSCRIPT_TARGET_DEFAULT` (`0`) and `TA_TINYSCRIPT_TARGET_BYTECODE`
  write native TSB, including all generated functions.
- `TA_TINYSCRIPT_TARGET_WASM` writes WebAssembly with no `tinyscript.bc`
  payload, including for generators and async functions.

`tinyscript inspect app.tsb` lists registers, constants, handlers and jump
targets; `tinyscript inspect --target wasm app.ts` lists WebAssembly bodies.
See [`cli.md`](cli.md) for build, runtime selection and inspection commands.

## Backend B: Standard WebAssembly

`ta_ir_emit` in `src/ir-wasm.c` walks the verified tree iteratively, selects
WebAssembly instructions and resolves branch depths. `src/emit.c` assembles
the module, types, imports and table. The module imports the runtime's
memory and exception tag; Tinyscript can merge it with the runtime into a
standalone module. It carries declarations and runtime metadata, but no
bytecode payload or interpreter entry for its guest bodies.

The merged module carries an instruction-free `tinyscript.metadata` payload
for runtime preparation and a separate `tinyscript.relocations` section for
inspection. It does not embed a complete guest module. Inspection opens the
full merged binary and lists the actual relocated guest bodies under guest
function indices. See the [merged format](wasm-host.md#runtime-metadata-and-inspection).

[`Collection`](wasm-host.md#collection) describes ordinary selection's root
facts and their late use by the shadow pass.

Selection records whether a call returns its result unchanged, with no
pending handler or cleanup. Tail transfers use `return_call` or
`return_call_indirect`. Other synchronous calls keep their caller on the
engine stack, even when the call target is unknown or recursive. Only
generators, async functions and module bodies with top-level `await` need
continuation plans. A synchronous caller of an async function receives
a promise and continues on the engine stack.

`src/shadow.c` exposes live references to collection and lowers bodies that
need a saved activation with `ta_suspend_rewrite`. Continuation control flow, operand effects
and handler destinations come from prepared machine continuation plans,
before physical WebAssembly instruction selection. The WebAssembly consumer
maps machine types to lanes, selects leaf instructions and saves locals and
operand lanes with a resume position and handler information. It emits
compiled resume states entered through `tinyscript.resume`.
The runtime helper handles suspension operations and retains traced generator
frames between entries; no WebAssembly engine stack remains alive across a
language yield. See [`wasm-host.md`](wasm-host.md) for the continuation table,
shadow-root and dynamic-module ABI.

This does not give external engines the native interpreter's exact resumable
instruction-fuel or offload contract. The CLI executes the original split or
merged bytes through Wasmtime's C API (`apps/cli/wasmtime.c`); exhausting its
engine fuel traps. The [compiler guide](compiler.md#after-the-compiler-preparation-and-the-interpreter)
describes how the CLI hosts dynamically compiled functions.
