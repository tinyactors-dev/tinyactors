# Running images on an external WebAssembly host

Backend B (`src/emit.c`) can emit a module for a JIT-compiling WebAssembly
engine (V8 in Node.js and browsers, Wasmtime) that links against
`tinyscript-runtime.wasm`, the freestanding C11 runtime compiled for
`wasm32`. The engine runs the program's code; the runtime runs the
intrinsics, owns the heap and holds the prepared image for the metadata
the intrinsics read (shapes, literals, regular expressions, functions).

## The module (`--target wasm-host`)

`tinyscript compile --target wasm-host` (`TA_TINYSCRIPT_TARGET_WASM_HOST`)
emits a module that differs from a `--target wasm` image only in these
parts:

| Part | `--target wasm` | `--target wasm-host` |
|---|---|---|
| memory | defined (literals at address 0), exported when needed | imported: `tinyscript.memory`, the runtime's |
| exception tag | defined, exported as `tinyscript.exception` | imported: `tinyscript.exception`, the runtime's |
| literals | active data segment | custom section `tinyscript.data`: version 1, flags (bit 0: the image exports its memory), the bytes |
| variable-width imports | `tinyscript.<name>` | `tinyscript.<name>/<parameter count>` (frame calls, whose lanes follow the call arity, and shape literals, whose lanes follow the field count) |
| `tinyscript.bc` | omitted | written: the runtime runs suspending functions from it |
| suspending functions | their code | a body that calls the runtime's `run_interpreted/N` (below), a table slot per width, the table exported as `tinyscript.table`, and custom section `tinyscript.interpreted` |
| mutable globals | WebAssembly globals | slots of the realm's globals in the runtime's memory (Globals, below); the WebAssembly globals stay, unused, so indices match |
| shadow stack | none | two `i32` globals after the bindings' and flags': the shadow pointer (a slot of the realm's globals like the others) and the realm's globals' address, which `tinyscript.globals` sets; each function with a call that may collect keeps its frame of roots at the pointer (Collection, below); custom section `tinyscript.shadow`: version 2, the pointer's global index, the count and indices of the functions the pass rewrote |

Every function, type, table and global index is the same in both forms,
so a function index names the same function to the engine and to the
runtime (the two globals of the shadow stack are only in the wasm-host
form, after all the others). A program whose regular expression compiles to a load table
(it reads fixed addresses of its own memory) is refused with
`TA_TINYSCRIPT_UNSUPPORTED`.

`ta_tinyscript_runtime_image` turns such a module back into the image
the runtime prepares: its own memory, data segment and tag in place of
the imports, plain import names, no `tinyscript.table` export, and an
`unreachable` body for each suspending function and each function the
shadow pass rewrote, whose register code runs in its place. `tinyscript run` does this for any
`--target wasm-host` module, so the native engine runs it as a check of
the conversion.

## The runtime (`tinyscript-runtime.wasm`)

`mise run wasm-host:build` builds `build/tinyscript-runtime.wasm`: the
library compiled for `wasm32-freestanding` with the pinned zig cc, and
the glue in `tools/wasm-runtime/`. It exports:

- `memory`, `exception` (the tag, `tools/wasm-runtime/throw.s`) and
  `__indirect_function_table`;
- one function per intrinsic, under the name the module imports and with
  its WebAssembly type (`wasm-runtime-exports.inc`, written by
  `tools/wasm-runtime/generate.c` from the intrinsic table; `name/N` for
  each width of a variable-width one), and `run_interpreted/N` for N
  from 0 to the widest frame;
- the host calls `ta_wasm_host_*`: `allocate` (room for the module's
  bytes), `open` (converts, prepares and opens a realm on an executor
  whose allocator grows the instance's memory), `globals_slot`,
  `call_slot` and `bind` (the module's `tinyscript.globals` and
  `tinyscript.call`, below),
  `enter` (before each call of an export), `drain` (after it: the
  promise jobs it queued), `export_result` and `box`
  (an export's typed result as a value), `result` (a value as CBOR, as
  `ta_tinyscript_read_result_cbor` gives it), `describe` (a thrown value
  as text), `status` and `reason` (why the last trap stopped a run).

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
or `build --target wasm-host --runtime full|core|PATH` takes either one,
and the tests run on both. A released `tinyscript`, and one
`mise run wasm-host:build` built, has both built in: `--runtime full`
(the default) and `--runtime core` need no file beside it. Each release
also ships `tinyscript-no-wasm` (`install.sh --no-wasm`), the same tool
without them, a 3.8 MB download instead of 6.4 MB on x86-64 Linux; there
`build --target wasm-host` needs `--runtime PATH` or `--no-link`.

- `build/tinyscript-runtime.wasm`, the full runtime, compiles at run
  time: `eval`, `new Function`, `evaluateScript` and
  `tinyscript:compiler` work as they do in `tinyscript run`. Use it when
  a program, or a library it loads, builds code from text.
- `build/tinyscript-runtime-core.wasm`, the core runtime, cannot compile
  at run time. `tools/wasm-runtime/no-compiler.c` takes the place of
  `src/compiler.c`, so those four end with `UNSUPPORTED` ("compiling at
  run time"), and the compiler and parsers they would reach are not in
  the file. It is about half the size: 1.87 MB against 3.60 MB on
  2026-12-06. A merged `bench/callbacks.js` is 1.78 MB (576 KB gzipped)
  against 3.46 MB (1.05 MB). It runs every program the full runtime
  runs that compiles nothing at run time. Use it for ahead-of-time
  programs where size matters.

`mise run wasm-host:test` runs the ladder on the full runtime, and
`--core` runs it on the core runtime, split, merged (`--merged`) and on
Wasmtime (`--wasmtime`). It also runs `tests/wasm-host/dynamic/`,
programs that compile code their host gives them at run time.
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

With `--all`, the full runtime fails only `call-depth.js`. The core runtime fails that test and the tests that
compile at run time, each with the refusal above. Neither runtime is
chosen for a program automatically: a computed name can reach `eval`, so
the program's code cannot prove that it never compiles at run time.

It imports one function, `tinyscript_host.service`, which answers a host
request or notification (`console.write`, `clock.now`, `random.next`, a
`tinyscript:host` request) synchronously with the reply frame.

A host (`tests/wasm-host/host.mjs` for Node.js) instantiates the
runtime, copies the module's bytes into it, calls `ta_wasm_host_open`,
instantiates the module with `{tinyscript: runtime.exports}`, sets the
the table entries `globals_slot` and `call_slot` to the module's
`tinyscript.globals` and `tinyscript.call`, puts each
`run_interpreted/N` in the slot of the module's `tinyscript.table` that
`tinyscript.interpreted` names for width N, calls `ta_wasm_host_bind`,
then calls `tinyscript.start` (the module's top level) and its exports,
each between `ta_wasm_host_enter` and `ta_wasm_host_drain`.

`tests/wasm-host/wasmtime-run.py` is the same host for Wasmtime (its
Python package, with exceptions enabled): `mise run wasm-host:test
--wasmtime` runs the ladder on it through `uv`.

## One module (`build --target wasm-host`)

`tinyscript build --target wasm-host app.ts` (and the older
`tinyscript compile --target wasm-host --link tinyscript-runtime.wasm`)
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
- the runtime functions that nothing reaches are left out: the roots are
  the runtime's imports, the exports a host calls (`ta_wasm_host_*`,
  `run_interpreted/N`), every function in its table (C function
  pointers, which any indirect call may reach), and the intrinsics the
  program calls; the intrinsics' exports go;
- the program's bytes stay in custom section `tinyscript.module`, which
  the host hands to `ta_wasm_host_open`.

The merged module imports only `tinyscript_host.service`. A host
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

## Suspension

A generator or an async function, and the body a module whose top
level awaits runs its steps in, suspends by saving its frame into a
heap record and resumes by putting it back on the run loop's stack
(`ta_generator_save`), which the engine's frames cannot do. On an
external host such a function runs on the runtime's run loop instead.
Its body in the module converts its arguments to value bits (an `f64`
lane's bits, an `i32` lane as a number's bits) and calls
`run_interpreted/N(function, arguments)` through its width's table slot.
The runtime starts the function from its register code (`tinyscript.bc`,
which `--target wasm-host` writes for this) above the host frame and runs
until it returns there, as for a guest frame an intrinsic starts; the
result comes back as bits and the body converts it to its lane. A
`next()` or a promise job then resumes the saved frame on the same run
loop. A function without register code traps with `UNSUPPORTED`.

The call goes through the module's table rather than an import because
an import would move every function index, which the runtime image must
keep. An exported generator (the embedder's, whose `yield` parks the run
for the host) keeps its body and does not run.

The jobs a call queued run when the host calls `ta_wasm_host_drain`
after it, with the jobs driver as the run loop's only frame, as they run
when an export's frame ends; a job's uncaught throw is the call's.

## How an intrinsic runs

Each exported intrinsic pushes a host frame (a synthetic frame like the
linked bridge's: a catch-all around an instruction that ends a run), its
operands, and runs the intrinsic with `ta_step_intrinsic`, as the run
loop does. Most return at once; the result is popped and returned to the
engine.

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
- **A guest frame the intrinsic starts** (a getter, a coercion, a host
  request's continuation; a callback a native calls runs on the engine,
  below) runs on the runtime's own run loop until it returns to
  the host frame: the runtime interprets the module's code from its
  prepared image, which the engine's module and the runtime share
  function for function. Both read and write one set of module bindings
  (Globals, below).
- **A host request** stops the run with `EFFECT` or `NOTIFY`; the runtime
  calls `tinyscript_host.service`, gives the reply to the realm, and runs
  on.

- **A regular expression's automaton** is not the module's to run: its
  tables are at image addresses, which name the prepared image's data,
  not the memory the module shares with the runtime. `regexp_descriptor`
  answers that a RegExp has none, so the module's search protocol calls
  the built-in `exec`, which matches in the runtime.

## Callbacks: the engine runs them

The runtime carries the reentrant built-ins as the native build does: the
read-only register bytecode of `builtins/*.ts`, compiled at build time
(`static const ta_builtins_module`), runs on the runtime's interpreter, and
its privileged intrinsics are not among the runtime's exports, so a
module can neither import nor call them.

When a native or a built-in in bytecode calls one of the module's
functions (an array callback, `call` and `apply`, a JSON replacer, a
getter), the executor asks its
`external_call` hook first, with the generic entry's window laid out on
the value stack: receiver, arguments up to the width, callee,
`new.target`, count. The runtime's hook runs the function on the engine,
through the module's export `tinyscript.call(slot, window)`, which the
host puts in a slot of the runtime's function table
(`ta_wasm_host_call_slot`) as it puts `tinyscript.globals`. A
`--target wasm-host` module with guest callables has it, and imports the
exception tag for it even when the program throws nothing.
`tinyscript.call` reads the window from the shared memory, calls the
function's slot of the module's table with `call_indirect`, and writes
the result's bits over the receiver. A value thrown out of the call is
caught by the export's `try_table` and written there instead, and the
export answers 1. The hook then pushes the value, and a throw goes on as
a native's pending throw. A Proxy trap and a construct are never asked:
they run on the run loop as before.

The engine therefore runs below frames of the runtime's run loop, and
the runtime keeps one host frame per entry from the engine:

- **Host frames.** The hook pushes another host frame above the native's
  frame, and records its depth and the value stack's height beneath it
  (`ta_host.home`, `ta_host.base`). The intrinsics the callback calls run
  and settle above that frame, and a value thrown out of them unwinds
  only to it. The frames beneath stay as they are, and their run goes on
  once the hook returns.
- **Suspension.** A callback that suspends (a generator or an async
  function) has no frame on the engine to save. Its body in the module
  calls `run_interpreted/N`, which starts it on the run loop above the
  callback's host frame, as for any other caller.

The loops that call a callback element after element (`forEach`, `map`,
`filter`, `reduce` and the other dense-array and typed-array visits, a
Map's and a Set's `forEach`, and `sort`'s comparator) call the hook
themselves, without a bytecode frame per element: natively they
run a single pure register block inline on the interpreter
(`ta_run_fast_function`), and on the wasm host they run any of the
module's functions on the engine that way, except a bound function or a
Proxy. The callback may change the list, grow the heap or throw, so the
loop reads its array again after each call (and leaves to the general
path when it is no longer a dense array, or a typed array's buffer was
detached), and a throw leaves the loop as any other throw does.

## Globals

The module's mutable globals (its bindings and their TDZ flags) live in
the realm's globals (`state->globals`), the slots the run loop reads
and writes for the same module's register code, eight bytes each in the
run loop's lanes: an `i64` as its bits, an `f64` as itself, an `i32` as a
number; the shadow pointer, an `i32`, in its slot's low four bytes.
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

Values the engine holds in locals and on its operand stack are invisible
to the collector, so the module keeps the ones a collection can find
live in a shadow stack of roots, in the runtime's memory, and the
runtime collects in the middle of a call: at an intrinsic's entry (the
general path, `ta_host_run`, and an object literal's, `ta_host_literal`),
its operands on the run loop's stack, once the heap has grown to the
next collection's size (twice what the last one kept, and at least
8 MiB more). A program that allocates far more than the realm's fixed
256 MiB heap within one call runs in a heap of the size its live values
need.

Backend B's pass (`src/shadow.c`) gives each function with a call that
may collect a frame of eight-byte slots at the shadow pointer. A call
may collect when it calls the runtime (an import or a table slot) or a
module function that may. The frame holds:

- each `i64` and `i32` local read after such a call, or in a loop with
  one, written as it changes: a parameter on entry, another local after
  each `local.set` and `local.tee`. A local that is only passed to a
  call is on the run loop's stack during it;
- each `i64` and `i32` value on the operand stack below such a call's
  operands, written to its depth's slot after the instruction that
  pushed it.

The frame starts at the pointer the function finds on entry; the pointer
moves to the frame's end, so a callee's frame starts past it, and back
before the function returns. A throw out of the function skips that
step: the function that catches it moves the pointer to its own frame's
end after the catch's landing, and the runtime calls the module only
through exports (which start the pointer at the region's base) and
`tinyscript.call`, which catches every throw. A function with nothing
to keep and no catch is left as it is, so code that stays in the module
(numbers, calls of functions that never reach the runtime) pays nothing.
The roots are conservative: the collector skips a slot that names no
live handle, and a slot an earlier frame left keeps at most what that
frame held.

The runtime finds the module's shadow section when it opens the module,
reserves a 16 MiB region for the frames, and roots the slots from its
base to the pointer, which it reads from its slot of the realm's
globals. It collects at
any depth, a callback's included: the run loop's frames and values
beneath are roots too, and a native that called the module reads its
array again after each call. `ta_wasm_host_stress(n)` collects at every
`n`th intrinsic call instead, which `tests/wasm-host/test.mjs --stress N`
uses to test the frames.

Between two calls of exports the engine holds handles only in the
module's globals. `ta_wasm_host_enter` collects there once the heap has
grown past twice what the last collection kept (and by at least 8 MiB):
it roots each `i64` and `i32` slot of the realm's globals. A collection moves payloads but keeps each value's
handle, so the globals need no update.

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

`mise run wasm-host:test --all` runs every `tests/*.js` and `tests/*.ts`:
325 of the 329 that `tinyscript run` runs give the same output on
Node.js, and the same with `--stress 50`. The rest:

- regular expressions matched by a load table are refused at compile
  time;
- the call-depth limit (`call-depth.js`: the engine's stack runs out
  first);
- timers (`abort.js`, `timers.js`, `order-catalog.ts`): the test's host
  answers no timer request.

## test262

`mise run wasm-host:t262 [--merged] [--core] [path...]` runs test262
twice, and compares each test's outcome. The first run uses
`tinyscript run`, as `mise run t262` does (`test262/run-one.sh`). The
second builds each test with `build --target wasm-host`, with `--runtime`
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

The list has two categories. The tests of SharedArrayBuffer, Atomics and
`$262.agent` are `shared-memory`: `tinyscript-runtime.wasm` lends its executors
no shared memory, so `new SharedArrayBuffer` is UNSUPPORTED on the
engine, and `tests/wasm-host/host.mjs` answers no `atomics.*` or
`agent.*` request. The `tco` tests are `tail-calls`: `tinyscript run`'s
register bytecode gives a tail call's frame the caller's place, while a
wasm-host module calls with `call`, not `return_call`, so a recursion
100,000 calls deep overflows the engine's stack.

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
(`build/benchmark/engines`), the `--target wasm-host` module with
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
