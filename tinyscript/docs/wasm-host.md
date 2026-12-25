# Running images on an external WebAssembly host

Backend B (`src/emit.c`) can emit a module for a JIT-compiling WebAssembly
engine (V8 in Node.js and browsers, Wasmtime) that links against
`tinyscript-runtime.wasm`, the freestanding C11 runtime compiled for
`wasm32`. The engine runs the program's code; the runtime runs the
intrinsics, owns the heap and holds the prepared image for the metadata
the intrinsics read (shapes, literals, regular expressions, functions).

## The module (`--target wasm`)

`tinyscript compile --target wasm` (`TA_TINYSCRIPT_TARGET_WASM`) emits a
module that shares the runtime's instance:

| Part | In a `--target wasm` module |
|---|---|
| memory | imported: `tinyscript.memory`, the runtime's |
| exception tag | imported: `tinyscript.exception`, the runtime's |
| literals | custom section `tinyscript.data`: version 1, flags (bit 0: the image exports its memory), the bytes |
| variable-width imports | `tinyscript.<name>/<parameter count>` (frame calls, whose lanes follow the call arity, and shape literals, whose lanes follow the field count) |
| engine metadata | `tinyscript.engine`: version 1, dispatch bypass and native-entry flags, and the native hooks that must run; no register-bytecode section or sidecar |
| compiled activations | compiled resume states, export `tinyscript.resume`, and custom section `tinyscript.continuations`: version 2, the runtime helper's table slot, the function count and pairs of function index and saved-frame width; the table is exported as `tinyscript.table` |
| mutable globals | slots of the realm's globals in the runtime's memory (Globals, below); the WebAssembly globals stay, unused, so indices match the runtime's image |
| shadow stack | three `i32` globals after the bindings' and flags': the shadow pointer (a slot of the realm's globals like the others), the realm's globals' address, which `tinyscript.globals` sets, and the current resume-frame address; each function with a call that may collect keeps its frame of roots at the pointer (Collection, below); custom section `tinyscript.shadow`: version 2, the pointer's global index, the count and indices of the functions the pass rewrote |

Every function, type, table and global index is the same in the module
and in the image the runtime prepares from it, so a function index names
the same function to the engine and to the runtime. A program whose
regular expression compiles to a load table (it reads fixed addresses of
its own memory) is refused with `TA_TINYSCRIPT_UNSUPPORTED`.

The runtime accepts only version 2 of `tinyscript.continuations`. Build
split modules and their runtime from the same revision. The section version
describes the frame metadata, not the private helper operations. A module
that calls an obsolete helper can pass the metadata check and trap on entry.
The compiler records
the exact width of each saved frame so the runtime can allocate it before
entering the function. The WebAssembly local count omits saved operands
and outgoing arguments and includes locals that never need saving.

The runtime prepares this module directly. It reads the declarations,
imports, table references, globals, literals and metadata, but does not
decode its function bodies into interpreter instructions. The
WebAssembly engine validates and runs those bodies. The loader checks
the explicit dispatch policy rather than recognizing instruction
patterns. A WebAssembly program containing register-bytecode sections
is refused; preparing it never converts it into a native image.

When a body piece needs at least eight boxed `undefined` values, selection
appends one private immutable global after the three host globals. That
piece and later ones read it with `global.get`. The count includes only
padding the selected call actually needs. The global takes no realm slot.

The runtime uses the width of `call_native_frame/N` at the call itself.
One module can import several widths. For linked code and compiled built-ins,
the runtime remembers the last import slot per intrinsic, checks the module
and operand count on reuse, and clears the module's entries on unlink.

## The runtime (`tinyscript-runtime.wasm`)

`mise run wasm-host:build` builds `build/tinyscript-runtime.wasm`: the
library compiled for `wasm32-freestanding` with the pinned zig cc, and
the glue in `tools/wasm-runtime/`. It exports:

- `memory`, `exception` (the tag, `tools/wasm-runtime/throw.s`) and
  `__indirect_function_table`;
- one function per intrinsic, under the name the module imports and with
  its WebAssembly type (`wasm-runtime-exports.inc`, written by
  `tools/wasm-runtime/generate.c` from the intrinsic table; `name/N` for
  each width of a variable-width one), and `continuation`, the compiled
  suspension helper;
- the host calls `ta_wasm_host_*`: `allocate` (room for the module's
  bytes), `open` (prepares the original module's metadata and opens a realm on an executor
  whose allocator grows the instance's memory), `globals_slot`,
  `call_slot` and `bind` (the module's `tinyscript.globals` and
  `tinyscript.call`, below),
  `enter` (before each call of an export), `drain` (after it: the
  promise jobs it queued), `export_result` and `box`
  (an export's typed result as a value), `result` (a value as CBOR, as
  `ta_tinyscript_read_result_cbor` gives it), `describe` (a thrown value
  as text), `status` and `reason` (why the last trap stopped a run).

These guest runtimes contain only compiled TypeScript built-ins. They do
not export the suites' `ta_wasm_run_*` interpreter interface. The suites'
interpreted comparison uses a separate `tinyscript-interpreter.wasm` with
bytecode built-ins (see `tools/suites/README.md`).

Source compiled at run time may be TypeScript. The generated
TypeScript parser is one function too large for the WebAssembly backend
to compile within a build machine's memory, so the runtime parses
TypeScript on tinyparse's VM instead (`tools/wasm-runtime/typescript-vm.c`):
at its first use it compiles the grammar from its schemes, which the
build embeds (`generate-parser --schemes`), in about 4 MiB, freezes it,
and parses with `tinyparse_finish`, which builds the generated parser's
tree. A packed grammar (`.tpg`) would be smaller to load, but its image
holds the packing build's structure sizes, which a wasm32 load refuses.

The build makes two runtimes, and both are supported targets: a host
or `build --target wasm --runtime full|core|PATH` takes either one,
and the tests run on both. A released `tinyscript`, and one
`mise run wasm-host:build` built, has both built in: `--runtime full`
(the default) and `--runtime core` need no file beside it. Each release
also ships `tinyscript-no-wasm` (`install.sh --no-wasm`). It omits the
two runtime images and still embeds Wasmtime, so it can run a merged
module. To build one, supply `--runtime PATH`. Use `--no-link` to emit
the program alone.

- `build/tinyscript-runtime.wasm`, the full runtime, compiles at run
  time: `eval`, `new Function`, `evaluateScript` and
  `tinyscript:compiler` work as they do in `tinyscript run`. Use it when
  a program, or a library it loads, builds code from text.
- `build/tinyscript-runtime-core.wasm`, the core runtime, cannot compile
  at run time. `tools/wasm-runtime/no-compiler.c` takes the place of
  `src/compiler.c`, so those four end with `UNSUPPORTED` ("compiling at
  run time"), and the compiler and parsers they would reach are not in
  the file. It runs every program the full runtime
  runs that compiles nothing at run time. Use it for ahead-of-time
  programs where size matters.

`mise run wasm-host:test` runs the ladder on the full runtime, and
`--core` runs it on the core runtime, split, merged (`--merged`) and on
Wasmtime (`--wasmtime`). It also runs `tests/wasm-host/dynamic/`,
programs that compile code their host gives them at run time.
`tests/wasm-timer-settlement.js` runs the timer and AbortSignal assertions
after a real top-level timer, and checks host-facing promise settlement.
`order-pricing.ts` is an order pricing engine built ahead of time. It
loads each version of a tenant's pricing rules as source text, through
a `tinyscript:host` request of `rules.load`. It then compiles the
discount with `tinyscript:compiler`'s `compile`, the eligibility test
with `new Function`, the minimum with `eval` and the loyalty programme
with `evaluateScript`, and evaluates the tax table in a `ShadowRealm`. It
prices orders with v1, reloads v2 in the same instance and prices them
again. A rule that does not parse, one that throws and one that does not
exist each end as an error the program catches. The hosts answer
`rules.load` from `dynamic/replies/rules.load/NAME.json`, as
`tinyscript run --host-replies DIR` does from `DIR/METHOD/NAME.json`.
On the full runtime it prints what `tinyscript run` prints. On the core
runtime it must end with the refusal above.

`--all` also reports the broader corpus separately from the required
ladder and dynamic programs. The Node.js test host supports SharedArrayBuffer
and Atomics within one runtime instance, including wait, waitAsync and notify;
it does not implement test262's worker agents or every asynchronous service.
The required `call-depth.js` case checks that the guest catches a `RangeError`
at its call limit and can keep running. The core runtime refuses programs that
compile at run time. Neither runtime is
chosen for a program automatically: a computed name can reach `eval`, so
the program's code cannot prove that it never compiles at run time.

It imports `tinyscript_host.service`, which answers a host
request or notification (`console.write`, `clock.now`, `random.next`, a
`tinyscript:host` request) synchronously with the reply frame.
Its argument addresses five little-endian `u32` fields: input address and
byte length, reply address and capacity, and reply byte length (initially
zero). A notification needs no reply. An asynchronous request can leave
the reply length zero and deliver its reply later through
`ta_wasm_host_reply`, followed by `ta_wasm_host_drain`. Hosts queue
`timer.set` by monotonic deadline and remove cancelled timers on
`timer.cancel`; each expired timer answers `[2, id, undefined]`. Drain
promise jobs before taking the next timer, and drain again after each
reply so a handler can cancel another timer or start one.

When top-level await reaches `WAITING` inside the compiled start call,
the runtime calls `service` with an empty input (address and length
zero). The host waits for its next asynchronous reply and writes that
frame in the same reply area, without re-entering WebAssembly. No next
event leaves the reply length zero and reports `WAITING` rather than
spinning or inventing a result. These are transport controls, not new
host-protocol frames. The Node and Python test hosts preserve synchronous
`call` methods: they wait for timer replies, drain jobs and unwrap a
fulfilled returned promise, or report its rejection or unresolved state.

Two further synchronous callbacks, `tinyscript_host.link` and
`tinyscript_host.execute`, link and enter code compiled at run time.

### Shared memory

Both runtimes lend their executors shared blocks through the existing shared-memory
provider interface. Blocks live outside the collected session heap, are zero-filled to their
maximum length, and are released after their last reference. Cloning a
SharedArrayBuffer opens the same block; growing it keeps its address stable.

The Node.js host and the CLI's embedded Wasmtime host answer the normal
`atomics.wait`, `atomics.waitAsync` and `atomics.notify` protocol frames through
`tinyscript_host.service`. No additional WebAssembly import is needed. A block id
contains a wasm32 descriptor address in its low 32 bits and an allocation
generation in its high 32 bits. The descriptor is the wasm32 layout of
`ta_tinyscript_shared_block`: data address at byte 0, maximum length at 4,
current length at 8, id at 16, and growable at 24. Hosts resolve and validate it
for each request, never retaining a native pointer or JavaScript view across
linear-memory growth. Waiter keys include the instance and block id, so reused
addresses and separate instances cannot wake each other's waiters.

Waits compare before joining the host's FIFO waiter list. The Node.js and CLI
hosts select the next timer or atomic settlement by its monotonic deadline or
notify time, including when several events are already overdue. Both an empty-input
service poll during top-level await and the between-call drain use that same selector.
Each delivered reply is followed by promise jobs before selecting again, so a
handler can cancel a timer or notify another waiter. The service callback never
re-enters the runtime. An unbounded waitAsync alone
does not keep the host loop alive. The CLI reuses its native agent waiter list,
lock, clock and condition variable. Shared blocks are local to the runtime's
linear memory; sharing them between independent stores or worker agents is not
implemented. The separate Python Wasmtime test adapter does not answer Atomics
requests.

### Code compiled at run time

The full runtime compiles dynamic source to WebAssembly, not bytecode.
It prepares the original generated bytes through the same metadata loader
as the primary program and retains one copy, with no converted runtime image.
`link(address) -> i32` receives four little-endian `u32` fields in the
runtime's memory: the module bytes' address, their length, an opaque
instance identity, and the instance's mutable globals' address. The
host instantiates those bytes against the current runtime's exports,
calls `tinyscript.globals` with that address, and binds `continuation`
as for the original module. It publishes the instance only after those
steps succeed, returning 1; a failure returns 0 and publishes nothing.
A zero byte length releases the instance identity. The host keeps that
identity callable until release, including while closures or suspended
calls still reach it. The byte view lasts only for the callback.

The CLI's Wasmtime host uses one store for the run, so linked modules
share the runtime's memory, table and exception tag. Wasmtime retains
instances until the store is deleted; releasing an identity removes its
host link but does not reclaim the instance or restore store capacity.
The host explicitly preserves Wasmtime 51's default ceiling of 10,000
instances created cumulatively in that store. The runtime, trusted
built-ins and, for split modules, the primary program count toward it,
as do dynamic instances, including any that instantiate successfully but
fail the subsequent binding steps. Exhaustion refuses the link and
prints Wasmtime's resource-limit diagnostic. Ending the run deletes the
store; a new run starts with fresh capacity. The CLI's `--max-memory`
limits linear-memory growth, not process RSS: retained instances, engine
code and other host allocations are outside that limit.

`execute(address) -> i32` receives four `u32` fields: the instance
identity, a table slot, a window address in the runtime's memory, and
the result's WebAssembly lane. An ordinary call enters that instance's
`tinyscript.call(slot, window)`. Slot `0xffffffff` enters its `main`
instead, writing the result over the window: an `i64` as its raw bits,
an `i32` or `f64` as a binary64 number. Slot `0xfffffffe` resumes a
suspension through `tinyscript.resume(function, window)`; the fourth
field is then the function index, not a lane. The callback returns 0
for a return and 1 for a throw. A throw's bits are written over the
window, using the current runtime's exception tag; the resume entry
uses its saved continuation record instead. All window views last only
for the callback. There is no interpreter fallback for these entries.

The Node.js and Wasmtime hosts implement both callbacks. Their dynamic
tests require the callbacks to run and reject a dynamic module carrying
`tinyscript.bc`. The core runtime still refuses dynamic compilation
before either callback is reached.

A host (`tests/wasm-host/host.mjs` for Node.js) instantiates the
runtime and binds its compiled built-ins. It copies the program's bytes
into the runtime, calls `ta_wasm_host_open`, instantiates the program
against the runtime's exports and sets the table entries
`globals_slot` and `call_slot` to the module's
`tinyscript.globals` and `tinyscript.call`, binds `tinyscript.resume`
to the runtime's resume table entry, and puts `continuation` in the
slot of the module's `tinyscript.table` that `tinyscript.continuations`
names. It calls `ta_wasm_host_bind`,
then calls `tinyscript.start` (the module's top level) and its exports,
each between `ta_wasm_host_enter` and `ta_wasm_host_drain`.

`tests/wasm-host/wasmtime-run.py` is the same host for Wasmtime (its
Python package, with exceptions enabled): `mise run wasm-host:test
--wasmtime` runs the ladder on it through `uv`.

## One module (`build --target wasm`)

`tinyscript build --target wasm app.ts` (and
`tinyscript compile --target wasm --link tinyscript-runtime.wasm`)
writes the program and the runtime as one module
(`ta_tinyscript_merge`, `src/wasm-merge.c`), merged by Tinyscript
itself from the two modules' bytes, with no linker:

- the runtime's sections come first and keep their indices; the
  program's types, tables, globals, tags and element segments follow,
  their indices moved past the runtime's through every instruction
  (calls, `call_indirect`, block types, `global.get`, `throw`,
  `try_table` catches, table and element operands);
- each of the program's `tinyscript.*` imports becomes a direct call of
  the runtime function exported under that name, and its memory and
  exception tag imports the runtime's own, so nothing crosses an instance
  boundary and an engine may inline a runtime function into the
  program's code;
- the program's own table becomes the module's second table, and its
  element segments name it;
- the runtime's exports stay available, including intrinsics the original
  program does not call: a dynamically compiled module can import them;
  those exports, the imports and every function in its table are roots
  when removing unreachable runtime functions;
- custom section `tinyscript.metadata` carries the guest declarations,
  locals and TinyScript custom metadata without guest instructions. The
  host hands that section's payload alone to `ta_wasm_host_open`, which
  prepares it with `ta_tinyscript_program_open`;
- a separate custom section, `tinyscript.relocations`, records the mapping
  needed to inspect the actual relocated guest bodies in the merged module.

### Runtime metadata and inspection

The `tinyscript.metadata` payload starts with the eight bytes
`{'T','S','M',0,1,0,0,0}`: a private metadata format, not a WebAssembly
module. The guest declaration sections and TinyScript custom metadata
follow. Section kind 14 replaces the code section and contains:

1. the number of defined guest functions, as an unsigned LEB128 integer;
2. for each defined function, in declaration order, an unsigned LEB128 byte
   length followed by that function's locals declaration bytes. Those bytes
   include the unsigned LEB128 local group count and each group's count and
   value type, but no instruction bytes or function-ending `end` opcode.

Runtime preparation passes this payload alone as
`ta_tinyscript_program_request.image`, with `inspection = 0`. There is no
complete embedded guest module or duplicate instruction stream to extract.
The WebAssembly engine validates and executes the merged module's code.

For disassembly, pass the **full merged binary** to
`ta_tinyscript_program_open` with `inspection = 1`, then call
`ta_tinyscript_disassemble`. The loader uses `tinyscript.relocations` to
map the actual relocated guest bodies to guest function indices; the listing
does not come from an unrelocated copy of the program. The instruction-free
metadata payload alone cannot supply those bodies.

The linker records the runtime prefixes for functions, types, globals,
tables and element segments, plus the linked function and tag indices of
the guest's imports. If identical guest imports resolve to one function,
the executable cannot distinguish them. Inspection names the first matching
import and rejects aliases with different intrinsic identities or signatures.

This format replaces the embedded-module format; there is no compatibility
path for it. Split WebAssembly modules and native bytecode images are
unchanged.

The merged module imports `tinyscript_host.service`, `link` and `execute`. A host
instantiates it once and treats its exports as both the runtime's and
the program's (`Runtime.openMerged` in `host.mjs`, `open_merged` in
`wasmtime-run.py`); `mise run wasm-host:test --merged` runs the
programs that way. The runtime's table holds most of its functions, so
leaving out what nothing reaches saves little: a merged ladder program
is about 3.0 MB against the runtime's 3.1 MB. Its data segments stay
whole, since code reaches them by address.

Speed of the merged module against the two modules, on the machine of
the speed table below (median warm milliseconds, the least of five runs
of 31): closures 0.34 → 0.27, backlog 0.69 → 0.58, dispatch 1.76 →
1.47, recent 0.64 → 0.58; scalar, calls, callbacks, policy, requests,
deduplicate, offsets, telemetry and fragments within noise; reduction
0.59 → 0.70 (its callbacks run on the runtime's interpreter). Sizes:
the runtime alone is 3,083,434 bytes (906,869 gzipped); a merged
callbacks.js is 2,951,975 bytes (893,065 gzipped), its program alone
6,565.

## Compiled activations and suspension

Guest functions, including generators, async functions and module
initializers, run on the WebAssembly engine. The compiler checks the call
graph for cycles that can leave work pending in a caller, including indirect
calls and runtime operations that can call guest code, such as a getter.
It retains compiled saved continuations for those cycles and the scheduler
entries that can reach them. An entirely tail-recursive cycle needs no saved
caller.

Eligible synchronous functions also have a bounded ordinary path: a fresh
call can keep its activation on the engine stack while ordinary engine fuel
covers its charge. The charge accounts for parameters, locals of every lane
and the machine plan's maximum operand height, with fixed headroom. This is
a conservative software budget, not an exact engine-stack measurement or a
portable stack-limit guarantee. Generators, async functions and the module
initializer use saved execution instead.

The runtime seeds this fuel at an unwound engine entry. Generated code keeps
it in the reserved high half of the shadow-pointer slot, separate from roots.
Ordinary framed calls, including acyclic bridges and zero-root bodies, deduct
their charge with saturation, restore the incoming fuel on return or tail
transfer, and reinstate their own charged budget at a catch landing. Insufficient
or absent fuel selects saved execution before that invocation's body runs;
it does not restart work already performed. Resume and scheduler-invoke entries
always select saved execution. Saved execution clears the fuel, and nested
runtime or cross-module entries do not replenish it while engine callers remain
live. A new budget is available after unwinding to a fresh engine boundary.

Both WebAssembly selectors use the target recorded on a dispatch during
[IR preparation](ir.md). A captured function can keep its identity even
when every invocation creates a different closure. A property read needs
proof of the field's contents: knowing its position in the object is
insufficient. For an unknown call the compiler considers which functions can reach the
caller as values. A function used only as the immediate target of a known
call need not be a callback. A function stored in an object, passed as an
argument or returned to the host can be one. If the compiler cannot account
for every reference, it considers the whole guest table. This analysis
changes the call graph only. The runtime still uses the actual closure and
its captured values.

For saved execution, the emitter generates a dispatcher over machine-plan
basic blocks. Only block leaders have dense state IDs: entry, branch targets,
catch landings and resume successors. The plan marks structural boundaries.
Once call targets and
tail transfers are known, the emitter adds resume entries only for actual
suspensions and calls that return through the scheduler. Straight-line
operations fall through without redispatch,
including across prepared body pieces. Intermediate results stay on the
WebAssembly operand stack until an operation needs a value below them,
a call can collect, or control reaches a branch, handler boundary or
resume point. The emitter writes those values to their shadow-frame slots
before crossing the boundary. A call that can reenter the cycle
saves its successor, arguments and active exception handler, calls the
runtime's `continuation` helper through the module's table, and returns
from the engine stack if the operation needs a callee. Only then does the
runtime start the callee. Return values and thrown completions
re-enter the compiled caller at that saved point. Beyond the bounded ordinary
path, recursive pending work consumes runtime-owned frames rather than an
unbounded chain of engine or runtime C activations. Both paths execute compiled
guest code; the fallback is not a bytecode interpreter.
The executor's existing frame and value-stack limits still apply; exceeding
one raises the guest RangeError while the caller's catch and finally states
are still available.

The helper can finish a data property read before copying the frame.
It uses raw lookup so a getter, trap or key conversion still goes through
the scheduler. A plain record assignment can finish after the copy, when
the operands are rooted and the write needs neither collection nor guest
code. Both paths return the result directly to the running body.

Some operations need no scheduler call at all. The compiler can prove
that a read of a fresh literal's own data property cannot invoke a getter.
When it lacks a proof, generated code can check the operands first. For
example, adding two primitives can allocate a string or throw, but it cannot
call `valueOf`. An object operand takes the saved path before conversion.
Own-key queries likewise keep the saved path for proxies.

For dynamic calls the compiler identifies its compact adapters by their
resolved function index. The scheduler can start a guest function or call
an unhooked native directly from the saved arguments. Bound functions,
proxies and hooked calls still use the full dispatcher.

The typed machine plan supplies operand heights, argument and result
types, value-join slots, suspension points and exception edges before
instruction selection. The emitter uses its selected leaf byte spans
directly, retaining each call's resolved target and argument-prefix bytes
from the ordinary import and definition fixups. It neither
decodes the finished body nor reconstructs its control flow or stack
effects. A body without its matching plan is refused. Pieces execute in
source order; a target just past a piece continues into the next piece,
or the final implicit return. Within a block, the first operation that can
throw installs its handler. Subsequent operations reuse it until the scope
changes. A body without a catch target initializes the absent handler once.

For a complete prepared function, machine liveness selects the locals
that need frame slots: the union live across any call, not just a
suspension. This keeps references rooted during ordinary calls that
collect and values needed by exception handlers as well as resume
successors. Other locals stay in engine locals, with no shadow store or
resume restore. The selected locals live directly in dense frame slots.
Reads and writes use those slots, so resume never has to rebuild a second
copy in engine locals. In a single body piece with at most 256 locals,
two non-parameter locals can share a slot if their live intervals on the
final control-flow graph do not overlap. Without interval information,
each selected local gets its own slot. Operand-stack slots keep their
original depths after that compact local region.
Parameters also have slots, since an initial entry returns to the dispatcher
before executing the body. Entry, resume, branches and exception landings
use the same layout.
Bodies without complete local-liveness facts retain a slot for every
local, as does an optional compact-local mapping that cannot fit in
scratch. Their machine plan is still required. These facts exist only
during WebAssembly compilation, in separate records rather than ordinary
function records. The selected width is recorded in the module's continuation
metadata; it does not change the host protocol.

Ordinary activations keep their saved slots in the executor's traced local
segments. Suspended generators use the generator protocol's saved heap record
and tracing (`ta_generator_save`), not register bytecode. A `next()`,
`throw()`, `return()` or promise job restores it and calls the module's
`tinyscript.resume(function, frame)` entry. That entry selects the
compiled function. Its prologue copies the complete saved frame into shadow
memory with a direct `memory.copy` whose constant byte length is eight times
the selected frame width. The copy is overlap-safe, including identical source
and destination addresses. Fresh entries instead zero that whole region with
`memory.fill` before writing headers and saved locals; dead operand slots must
also be cleared because the whole frame is conservatively traced. Neither
operation calls the continuation helper. These instructions require the
standard bulk-memory feature, which the runtimes already use. Inspection
validates both operations' three i32 operands and declared memory-zero indices,
records their writes and lists their names; merging preserves the instructions.
On resume the compiled prologue delivers the input directly to the frame-relative offset
recorded at the call or suspension. The low bit requests conversion of a
numeric result to an integer. A zero offset or a thrown completion skips
the store. Dispatch then continues at the saved successor. Original catch and
finally edges remain compiled states, so a pending return can pass
through a finally that yields. The runtime handles the next suspension
only after the engine call returns. Running values are roots in the
shadow stack; waiting callers are roots in their runtime frames, and
suspended values are roots in the saved generator frame.

The helper goes through the module's table rather than an import so it
does not move existing function indices. An exported generator (the
embedder's, whose `yield` parks the run for the host) is distinct from a
JavaScript generator and still cannot suspend on this host.

The jobs a call queued run when the host calls `ta_wasm_host_drain`
after it, with the jobs driver as the run loop's only frame, as they run
when an export's frame ends; a job's uncaught throw is the call's.

## How an intrinsic runs

Each exported intrinsic pushes a host frame, an explicit runtime
continuation that catches an outstanding request's exception and stops
a nested run without a trap. It then pushes its operands and runs the
intrinsic with `ta_step_intrinsic`, as the run loop does. Most return at
once; the result is popped and returned to the engine.

- **A thrown value** (from the intrinsic, or a pending error it left,
  thrown as the run loop throws one) is caught by the host frame and
  thrown to the engine as the `exception` tag with the value's bits; the
  module's `try_table` catches it as it catches its own throws. The throw
  leaves the runtime's C frames without their epilogues, so it first puts
  the C stack pointer back where it was when the engine called in
  (`throw.s`): the top of the stack for an export's call, or where the
  callback's call left it (below).
- **A module namespace** reads its bindings from the realm's globals,
  which are the module's (Globals, below).
- **A guest frame the intrinsic starts** (a getter, a coercion, a
  constructor or a Proxy trap) re-enters compiled code through
  `tinyscript.resume`. The entry selector's high bit requests an ordinary
  call rather than a saved continuation. The adapter checks the remaining
  bits against the module's original defined functions, excluding imports
  and private helpers. One page dispatch serves both modes. Each page of
  at most 128 functions routes the selector to a shared signature wrapper;
  the wrapper handles argument and result conversion and the saved-frame
  convention. Bounded typed dispatch helpers make direct calls to the
  selected guest function, with at most 32 targets per leaf. These helpers
  are appended after the module's existing functions and never enter its
  guest table. Imports, out-of-range indices and attempts to resume an
  ordinary body trap. For an ordinary call the wrapper loads the declared
  arguments from the runtime frame and initializes saved state when the
  target uses it; the iterative dispatcher then runs its compiled blocks.
  The outer adapter catches exceptions once. When saved frames are present,
  it resolves the retained frame before writing an exception, as a saved
  wrapper does for a result after a tail chain. The runtime's shared
  completion handling applies the constructor or trap's return rules.
  There is no interpreter copy of the guest function.
- **A host request** stops the run with `EFFECT` or `NOTIFY`; the runtime
  calls `tinyscript_host.service`, gives the reply to the realm, and runs
  on.

- **A regular expression's automaton** is not the module's to run: its
  tables are at image addresses, which name the prepared image's data,
  not the memory the module shares with the runtime. `regexp_descriptor`
  answers that a RegExp has none, so the module's search protocol calls
  the built-in `exec`, which matches in the runtime.

## Callbacks: the engine runs them

Both WebAssembly runtimes carry `builtins/*.ts` compiled to WebAssembly
at build time, with immutable declaration, frame, table and literal
metadata. They contain no register bytecode for those functions. The
native library separately compiles the same sources to register bytecode.

Before opening a program, the host reads the built-ins' module through
`ta_wasm_host_builtins_image` and `ta_wasm_host_builtins_length`, instantiates
it against the runtime's memory and exception tag, and binds its
`tinyscript.globals` and `tinyscript.resume` to the runtime table slots
returned by `ta_wasm_host_builtins_globals_slot` and
`ta_wasm_host_builtins_resume_slot`. It also binds the continuation helper
in the built-ins' table, just as for a program. The runtime supplies the
built-ins' globals when it binds the program. Built-in calls and their
async continuations enter this compiled instance on the engine; nested
guest calls share the shadow stack, preserving the outer built-in's roots.

Only this trusted instance receives aliases for the runtime exports
prefixed `tinyscript.private.`. A program cannot import a privileged
intrinsic: the loader rejects it, its ordinary import name is not
exported, and the private entry also refuses execution outside the
built-ins' module.

When a native or a compiled built-in calls one of the module's
functions (an array callback, `call` and `apply`, a JSON replacer, a
getter), the executor starts a runtime frame with the generic entry's
window: receiver, arguments up to the width, callee, `new.target`, count.
The WebAssembly runtime leaves `external_call` unset: callbacks use the
same iterative compiled-activation dispatcher as direct calls. A nested
array callback can start another array operation without retaining a
synchronous engine-to-runtime-to-engine call chain.

Each engine entry borrows a temporary host frame and restores its module,
shadow pointer, ordinary engine fuel and runtime boundary before the next
dispatch. A nested entry starts with no ordinary fuel rather than resetting
the caller's allowance. A callback's values remain rooted in its saved runtime
frame while a native driver runs.
The driver's existing completion handling receives its result or throw;
constructors and Proxy traps retain their own return rules. Dynamically
linked functions use the same frames behind their module/realm bridge.

Array and collection visits and sort comparators resume their native driver
after each compiled callback. The callback may change the list, grow the heap
or throw; the driver's existing revalidation and exception handling still
apply. No guest callback body is interpreted.

## Globals

The module's mutable globals (its bindings and their TDZ flags) live in
the realm's globals (`state->globals`), the slots the run loop reads
and writes for the same module's register code, eight bytes each in the
run loop's lanes: an `i64` as its bits, an `f64` as itself, an `i32` as a
number; the shadow pointer, an `i32`, in its slot's low four bytes.
That slot's high four bytes hold ordinary engine fuel, not a traced value.
`ta_wasm_host_bind` gives their address to the module's
`tinyscript.globals(address)`, which keeps it in a global, and Backend
B's pass (`src/shadow.c`) writes each `global.get` and `global.set` of a
mutable global as a load and a store at its slot. So the engine's code,
the runtime's interpreted code, a module namespace and the collector see
one set of bindings, and nothing copies them: a callback, a run of the
runtime's own and a namespace read cost no copy of the globals. Zod's
bundle has 1134 of them, which a callback had copied both ways.
Read-only globals (constants of a module without a top level to run)
stay WebAssembly globals.

## Collection

The collector cannot see the engine's locals or operand stack. The module
keeps live references on a shadow stack in runtime memory. At an intrinsic's
entry (`ta_host_run` or `ta_host_literal`), the operands are on the run
loop's stack and the runtime can collect, even in the middle of a call.

After collection, the runtime allows the heap to grow by the largest of
2 MiB, the live payload size, and half the growth since the previous
attempt. Only that last term is capped at 8 MiB. A burst of allocations
can therefore delay the next collection without permanently raising the
threshold. To leave room for scratch, the runtime caps growth at half
the remaining space, with a minimum interval of 64 KiB near the ceiling.

For example, if 160 MiB survives collection in a 256 MiB heap, the next
target is 208 MiB. Doubling the live size would put the target beyond
the end of the heap. A failed collection defers the next ordinary attempt
by 2 MiB. An allocation can still fail if it needs more space than remains
before the next safe point.

Ordinary WebAssembly selection (`src/ir-wasm.c`) retains calls, pending
operand values, local/global accesses, loops and handler landings as
compilation-only root facts. At module emission, after call linking,
`src/emit.c` computes which functions may collect to a fixed point:
runtime imports, table calls and suspending functions may collect, as
do their callers. `src/shadow.c` combines that result with the retained
facts to choose roots and insertion sites, then copies byte spans with
the required instrumentation. It does not decode bodies or reconstruct
their control flow or stack effects. Facts must match the completed body;
missing facts or workspace refuse emission rather than weaken rooting.

A root frame consists of eight-byte slots at the shadow pointer. It holds:

- each `i64` and `i32` local read after such a call, or in a loop with
  one, written as it changes: a parameter on entry, another local after
  each `local.set` and `local.tee`. A local that is only passed to a
  call is on the run loop's stack during it. A read does not require a
  slot when a write in the same straight-line region follows the last
  possibly collecting call. Joins, loop boundaries, branches, handler
  landings and separately emitted body pieces end that proof; reads in
  a loop with a collecting call remain conservative. If any read still
  requires a local's slot, every write of that local updates it;
- each `i64` and `i32` value on the operand stack below such a call's
  operands, written to its depth's slot after the instruction that
  pushed it.

The frame starts at the pointer the function finds on entry; the pointer
moves to the frame's end, so a callee's frame starts past it, and back
before the function returns. A throw out of the function skips that
step: the function that catches it moves the pointer to its own frame's
end after the catch's landing, and the runtime calls the module only
through exports (which start the pointer at the region's base) and
`tinyscript.call`, which catches every throw. Fuel accounting is independent
of root count: a zero-root body can still need a charge to bound ordinary
recursion. A body needing neither roots, fuel accounting nor mutable-global
rewrites is left unchanged. The roots are conservative: the collector skips
a slot that names no live handle, and a slot an earlier frame left keeps at
most what that frame held.

The runtime finds the module's shadow section when it opens the module,
reserves a 16 MiB region for the frames, and roots the slots from its
base to the pointer, which it reads from its slot of the realm's
globals. It collects at
any depth, a callback's included: the run loop's frames and values
beneath are roots too, and a native that called the module reads its
array again after each call. `ta_wasm_host_stress(n)` collects at every
`n`th intrinsic call instead, which `tests/wasm-host/test.mjs --stress N`
uses to test the frames on both Node.js and Python Wasmtime (`--wasmtime`).

Between two calls of exports the engine holds handles only in the
module's globals. `ta_wasm_host_enter` collects there once the heap reaches
the same adaptive target: it roots each `i64` and `i32` slot of the realm's
globals. A collection moves payloads but keeps each value's handle, so the
globals need no update. Stress collection bypasses the target, including
the ordinary failure backoff.

The promise jobs `ta_wasm_host_drain` runs are such calls too: each job
calls the module from the runtime's run loop, and between two jobs no
frame of the module is on the stack. Once the heap has grown to the next
collection's size, the jobs driver ends with the rest of the jobs
queued, the heap collects as it does between exports, and the driver
starts again. A program that allocates across many jobs (callbacks of
`then`, the vitest runner's tests) runs in a heap of the size its live
values need.

A host must not keep a value's bits from one call to the next unless it
roots them: it reads a result (`ta_wasm_host_result`) or a thrown value
(`ta_wasm_host_describe`) before it calls the next export, and a value
it holds across the drains after a call (a promise it waits on) it gives
to `ta_wasm_host_keep`, whose slot roots one value until the next.

## What does not run yet

`mise run wasm-host:test --all` runs every `tests/*.js` and `tests/*.ts`.
The targeted SharedArrayBuffer and Atomics programs run on Node.js, split
and merged, and on the CLI's embedded Wasmtime host. A complete corpus
count has not been remeasured since adding shared memory. Known remaining
limitations include:

- regular expressions matched by a load table are refused at compile
  time;
- timers (`abort.js`, `timers.js`, `order-catalog.ts`): the test's host
  answers no timer request.

## test262

`mise run wasm-host:t262 [--merged] [--core] [path...]` runs test262
twice, and compares each test's outcome. The first run uses
`tinyscript run`, as `mise run t262` does (`test262/run-one.sh`). The
second builds each test with `build --target wasm`, with `--runtime`
when merged and `--no-link` when split, and runs it on Node.js
(`tests/wasm-host/t262.mjs`). Both runs prepare a test the same way:
strict mode, the harness files, the skips of `test262/skips.xml`, and
`$DONE` for async tests. Every `*_FIXTURE*` file beside the test is
linked in, and then the directory is passed as `--import-candidates`.
A Script's `$262` comes from `test262/host-262.js`, compiled beside the
test with `--script --global`, whose export the host calls before
`main`. A test that names `AbstractModuleSource` gets the one
`tinyscript:module-source` exports on its `$262`. An intl402 test's
host answers `intl.localeData`, `intl.calendarData` and `intl.timeZone`
from `test262/intl-data` and `test262/intl-zones`, as the CLI does with
`--locale-data` and `--time-zone-data`. Both runs also classify a
result the same way.

The runner keeps a pool of workers (half the CPUs by default). Each
worker compiles the runtime once and instantiates it fresh for every
test. A worker that runs past a test's timeout is stopped and replaced.
On the machine of the speed table, 52,338 tests take about 13 minutes
split. A merged module is compiled per test, about 9 tests a second per
worker.

A test that `tinyscript run` passes and the engine fails is a divergence.
It must be listed with its category in
`tests/wasm-host/t262-divergences.txt`, and the list only shrinks: the
task fails on an unlisted divergence and on a listed test that now
agrees. With `--core`, the core runtime's refusals to compile at run time
are counted apart.

On 2026-12-07 (`main` at 43a756f30, the harness preparing tests as
run-one.sh does), every directory run.sh runs, each program merged with
the full runtime, on Node.js 26.13.1 with three workers:

| | pass | fail | skipped |
|---|---:|---:|---:|
| `tinyscript run` | 46,512 | 1,053 | 4,773 |
| wasm-host, merged | 46,514 | 1,051 | 4,773 |

All but one of `tinyscript run`'s passes passed merged. The exception was
`built-ins/ShadowRealm/prototype/evaluate/throws-syntaxerror-on-bad-syntax.js`,
which is now fixed. The runtime began with no native fuel until its
first nested run, so the first source compiled at run time paused and
finished in the next run. That was after ShadowRealm's evaluate had
passed its failure branch, so the SyntaxError reached the evaluate as a
throw, and it became a TypeError. `built-ins/ShadowRealm`, rerun split
and merged after the fix, has no divergence, and the list of
divergences is empty. Three tests pass only on the engine:
`order-of-operations.js` of Temporal's `Duration.prototype.round`,
`Instant.prototype.since` and `Instant.prototype.until`, which also fail
under `mise run t262`.

The remaining `shared-memory` entries cover SharedArrayBuffer,
Atomics and `$262.agent`. Those recorded entries have not been remeasured since
shared blocks and single-instance Atomics became available; worker-agent requests
remain unsupported.

Ordinary guest calls in verified tail position use
`return_call`; the guest dispatcher's table transfer uses
`return_call_indirect`. Both release the caller's shadow roots before the
transfer, so direct and mutual recursion and dispatched tail calls do not
grow the engine's stack. A pending catch, finally, result conversion or other
computation keeps the caller live. When a function mixes tail and non-tail
calls, a tail transfer reuses the saved activation even if the callee needs
a different frame width. All 31 in-scope `tail-calls` cases pass on Node.js
in both split and merged output.

The first run found 32 divergences, which are now fixed. 18 were URI
tests that throw tens of thousands of errors in one call: each throw to
the engine lowered the runtime's C stack pointer, until it ran off the
stack. 14 were module tests that read the module's own bindings through
its namespace object, which read the runtime's stale copy of the
module's globals.

## Speed

Median warm milliseconds of one call of `main` (11 runs), on
2026-12-07 (`main` at 1dbbaff8 with the callback loops calling the
engine), an Intel Xeon at 2.60 GHz (4 CPUs, an Amp orb), Node.js
26.13.1: `tinyscript run` and QuickJS-ng natively
(`build/benchmark/engines`), the `--target wasm` module with
`tinyscript-runtime.wasm` on Node.js (`tests/wasm-host/bench.mjs`), the
same program merged with the runtime (`compile --link`, `bench.mjs
--merged`), and quickjs-wasi on Node.js (`bench/quickjs-wasi/run.mjs`).

| Workload | tinyscript (native) | QuickJS-ng (native) | wasm-host (Node.js) | merged (Node.js) | quickjs-wasi (Node.js) |
|---|---:|---:|---:|---:|---:|
| scalar | 1.92 | 8.14 | 0.20 | 0.22 | 11.5 |
| checksum | 0.22 | 0.47 | 0.52 | 0.45 | 2.00 |
| calls | 2.27 | 15.1 | 0.22 | 0.22 | 20.2 |
| reconnect | 7.95 | 28.8 | 0.60 | 0.61 | 53.9 |
| deadline | 2.21 | 7.50 | 0.16 | 0.12 | 10.4 |
| collector | 0.35 | 1.51 | (an exported generator) | (an exported generator) | (differs) |
| fragments | 0.07 | 0.21 | 0.26 | 0.26 | 0.59 |
| deduplicate | 1.22 | 6.38 | 1.40 | 1.35 | 9.84 |
| offsets | 0.36 | 2.86 | 0.73 | 0.77 | 5.78 |
| recent | 0.26 | 1.00 | 0.51 | 0.34 | 2.44 |
| backlog | 0.32 | 0.51 | 0.70 | 1.13 | 1.55 |
| policy | 0.32 | 0.71 | 0.36 | 0.24 | 2.01 |
| callbacks | 0.30 | 0.65 | 0.35 | 0.28 | 2.43 |
| closures | 0.63 | 0.94 | 0.45 | 0.30 | 3.40 |
| reduction | 0.15 | 0.29 | 0.88 | 0.91 | 0.55 |
| requests | 0.98 | 3.00 | 1.60 | 1.97 | 4.12 |
| telemetry | 0.06 | 0.14 | 0.44 | 0.36 | 0.64 |
| dispatch | 2.87 | 9.33 | 1.92 | 1.43 | 17.9 |

The medians of the short workloads move between runs as V8 tiers the
code up: five medians of 31 runs each, split and merged, gave
`reduction` 0.55 to 1.07 and 0.74 to 1.06 ms, `backlog` 0.69 to 0.83
and 0.64 to 0.92, `callbacks` 0.21 to 0.26 and 0.22 to 0.24, `closures`
0.29 to 0.39 and 0.27 to 0.35. Before the callback loops called the
engine (the table of 4b7480ab), `callbacks` was 0.46 and `closures`
0.82 ms.

The table predates the shadow stack (Collection). Measured the same way
as below (both builds in one Node.js process, 400 alternate calls, on
2026-12-07 at 443da123), its frames cost nothing where the module never
calls the runtime (`scalar`, `calls`, `reconnect`, `deadline`), 2 to 4%
in most workloads, and 6 to 10% in `checksum`, `closures`, `dispatch`
and `reduction`, whose loops call intrinsics with values held below the
call; the modules grow by about 12%. The globals in the realm's memory
(Globals) cost the same workloads nothing (0.98 to 1.04 of before), and
halve a Zod v4 workload (200 orders through `safeParse`, a module of
1134 globals): 27.5 to 14.6 ms a warm call, against 7 ms for
quickjs-wasi on the same program bundled. Direct exports for
`value_truth`, `value_equal`, `value_typeof`, `cell_new`, `cell_init`,
`module_initialized` and `string_equal` take another 6 to 11% off it
(0.89 to 0.94 of before, three runs of 300 alternate calls).

Libraries, median warm milliseconds of a call of `main` on 2026-12-07,
the same machine: Zod 4.6.7 as above, Valibot 1 (the same orders
through `safeParse`, bundled with esbuild, since its index exports more
names in one statement than the compiler supports) and XState
6.0.0-beta.8 (100 runs of a seven-event checkout through `transition`).
Native is `tinyscript run` of the program calling `main` 201 times (41
for XState) less a run calling it once; quickjs-wasi runs each program
bundled.

| Workload | tinyscript (native) | wasm-host (Node.js) | merged (Node.js) | quickjs-wasi (Node.js) |
|---|---:|---:|---:|---:|
| Zod | 11.1 | 13 to 15 | 14 to 17 | 7.0 |
| Valibot | 4.2 to 5.1 | 8.1 | 8.3 | 5.6 |
| XState | 72 to 83 | 94 to 114 | 94 | 68 |

The wasm-host module is 1.2 to 1.8 times the native interpreter on
these, and most of the distance to quickjs-wasi is the native
interpreter's own: the same object-model C runs in both. In Zod, a
write to `globalThis` marks the realm's builtins patched, and every
later bare `Object` or `Array` then reads the global environment
instead of the built-in (`read_intrinsic_binding`), natively too.

Code that stays in the module (numbers, calls, shapes the compiler
resolved) runs 10 to 100 times faster than quickjs-wasi and faster than
the native interpreter. The hottest intrinsics (`value_add`,
`value_relational`, `number_remainder`, `value_number`, cells and closure
captures, `read_intrinsic_binding`, `call_unary`, `dispatch_slot`,
`value_read_field`, `array_read`, `array_write`, `property_write`) have direct exports
(`tools/wasm-runtime/runtime.c`): a fast path in C that needs no run
loop, and the general form (`ta_host_run`) only when it misses. An
object literal (`shape_literal/N`) makes its record without the run
loop's import lookup and dispatch (`ta_host_literal`): `requests` is
about 5% faster for it, measured as both runtimes called alternately in
one Node.js process (400 calls each, three runs). A property write to
an ordinary record that no accessor, native setter or read-only property
can intercept is made by `ta_record_write_plain` (`src/property.c`), the
general plan's record write without the tests that cannot pass there.
A write to a dense array at an index it holds, or one past its end,
stores the element in place. Measured the same way, these two cut
`requests` from 2.20 to 1.24 ms. A call of its `main` now takes the
general form (`ta_host_run`) three times in all; each of its 8,000
iterations crosses into the runtime twelve times, every crossing a
direct export (two `shape_literal/2`, `property_write`, `array_read`,
`array_write`, two `value_read_field`, `read_intrinsic_binding`,
`call_unary`, `value_add`, `value_number`, `number_remainder`). Its
time is the object model's own C (a literal's record, a field added to
it, field and element reads: `ta_construct_literal`,
`ta_record_write_plain`, `ta_read_field`, `ta_array_element`), compiled
to WebAssembly, the same code the native interpreter calls. Measured
as five medians of 31 runs it is 1.05 to 1.36 ms split and 1.23 to
1.27 ms merged, against 0.98 ms natively; the medians of 11 runs in the
table above include calls V8 has not yet tiered up. Code whose
work is in other intrinsics (collections, strings) pays a call through
`ta_host_run` per intrinsic and lands between the native interpreter
and quickjs-wasi.
