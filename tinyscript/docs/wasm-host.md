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

Every function, type, table and global index is the same in both forms,
so a function index names the same function to the engine and to the
runtime. A program whose regular expression compiles to a load table
(it reads fixed addresses of its own memory) is refused with
`TA_TINYSCRIPT_UNSUPPORTED`.

`ta_tinyscript_runtime_image` turns such a module back into the image
the runtime prepares: its own memory, data segment and tag in place of
the imports, plain import names, no `tinyscript.table` export, and an
`unreachable` body for each suspending function, whose register code
runs in its place. `tinyscript run` does this for any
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
  whose allocator grows the instance's memory), `save_slot`,
  `load_slot` and `bind` (the module's globals functions, below),
  `enter` (before each call of an export), `drain` (after it: the
  promise jobs it queued), `export_result` and `box`
  (an export's typed result as a value), `result` (a value as CBOR, as
  `ta_tinyscript_read_result_cbor` gives it), `describe` (a thrown value
  as text), `status` and `reason` (why the last trap stopped a run).

The library image (JSON's replacer and reviver, the wide visitors) is
compiled at its first use from TypeScript sources. The generated
TypeScript parser is one function too large for the WebAssembly backend
to compile within a build machine's memory, so the runtime parses
TypeScript on tinyparse's VM instead (`tools/wasm-runtime/typescript-vm.c`):
at its first use it compiles the grammar from its schemes, which the
build embeds (`generate-parser --schemes`), in about 4 MiB, freezes it,
and parses with `tinyparse_finish`, which builds the generated parser's
tree. A packed grammar (`.tpg`) would be smaller to load, but its image
holds the packing build's structure sizes, which a wasm32 load refuses.

The build makes two runtimes, and both are supported targets: a host
or `compile --link` takes either one, and the tests run on both.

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
Wasmtime (`--wasmtime`). With `--all`, the full runtime fails only
`call-depth.js`. The core runtime fails that test and the tests that
compile at run time, each with the refusal above. Neither runtime is
chosen for a program automatically: a computed name can reach `eval`, so
the program's code cannot prove that it never compiles at run time.

It imports one function, `tinyscript_host.service`, which answers a host
request or notification (`console.write`, `clock.now`, `random.next`, a
`tinyscript:host` request) synchronously with the reply frame.

A host (`tests/wasm-host/host.mjs` for Node.js) instantiates the
runtime, copies the module's bytes into it, calls `ta_wasm_host_open`,
instantiates the module with `{tinyscript: runtime.exports}`, sets the
two table entries `save_slot` and `load_slot` to the module's
`tinyscript.save_globals` and `tinyscript.load_globals`, puts each
`run_interpreted/N` in the slot of the module's `tinyscript.table` that
`tinyscript.interpreted` names for width N, calls `ta_wasm_host_bind`,
then calls `tinyscript.start` (the module's top level) and its exports,
each between `ta_wasm_host_enter` and `ta_wasm_host_drain`.

`tests/wasm-host/wasmtime-run.py` is the same host for Wasmtime (its
Python package, with exceptions enabled): `mise run wasm-host:test
--wasmtime` runs the ladder on it through `uv`.

## One module (`compile --link`)

`tinyscript compile --target wasm-host --link tinyscript-runtime.wasm`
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
  which the module holds while the engine runs. In a module with a
  namespace object, each intrinsic that takes the general path first
  copies the module's globals into the realm's.
- **A guest frame the intrinsic starts** (a getter, a coercion, a host
  request's continuation; a callback a native calls runs on the engine,
  below) runs on the runtime's own run loop until it returns to
  the host frame: the runtime interprets the module's code from its
  prepared image, which the engine's module and the runtime share
  function for function. Before that run the runtime copies the module's
  globals in (`tinyscript.save_globals`, through the function table) and
  after it copies them back (`tinyscript.load_globals`), so both see one
  set of module bindings.
- **A host request** stops the run with `EFFECT` or `NOTIFY`; the runtime
  calls `tinyscript_host.service`, gives the reply to the realm, and runs
  on.

- **A regular expression's automaton** is not the module's to run: its
  tables are at image addresses, which name the prepared image's data,
  not the memory the module shares with the runtime. `regexp_descriptor`
  answers that a RegExp has none, so the module's search protocol calls
  the built-in `exec`, which matches in the runtime.

## Callbacks: the engine runs them

When a native calls one of the module's functions (a callback a driver
calls, `call` and `apply`, a JSON replacer), the executor asks its
`external_call` hook first, with the generic entry's window laid out on
the value stack: receiver, arguments up to the width, callee,
`new.target`, count. The runtime's hook runs the function on the engine,
through the module's export `tinyscript.call(slot, window)`, which the
host puts in a slot of the runtime's function table
(`ta_wasm_host_call_slot`) as it puts the globals functions. A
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
- **Globals.** A run of the runtime's own holds the module's globals
  (`ta_host.inside`). The hook gives them back to the module before the
  callback runs and takes them again after it, so a callback started
  from interpreted code (a generator's body) sees the bindings that code
  wrote, and that code sees what the callback wrote.
- **Suspension.** A callback that suspends (a generator or an async
  function) has no frame on the engine to save. Its body in the module
  calls `run_interpreted/N`, which starts it on the run loop above the
  callback's host frame, as for any other caller.

A callback that is a single pure register block never reaches the
hook: the visit driver and sort run it inline, on the runtime's
interpreter (`ta_run_fast_function`), without the driver's round trip
per element. With that inline path turned off on the wasm host,
`callbacks` goes from 0.46 to 0.25 ms and `closures` from 0.82 to
0.39 ms, while `reduction` goes from 0.71 to about 1.0 ms. Its
callback is trivial, so the driver's per-element round trip outweighs
what the engine saves.

## Collection

Values the engine holds in locals and on its operand stack are invisible
to the collector, so nothing collects while an export runs: the realm's
heap is a fixed 256 MiB workspace, and a program that outgrows it within
one call ends with `LIMIT`. Collecting in the middle of a call would
need the module to keep its handles where the collector sees them (a
shadow stack of roots), which is not done.

Between two calls of exports the engine holds handles only in the
module's globals. `ta_wasm_host_enter` collects there once the heap has
grown past twice what the last collection kept (and by at least 8 MiB):
it takes the module's globals (`tinyscript.save_globals`) and roots
every `i64` one. A collection moves payloads but keeps each value's
handle, so the globals need no update. A host must not keep a value's
bits from one call to the next: it reads a result (`ta_wasm_host_result`)
or a thrown value (`ta_wasm_host_describe`) before it calls the next
export.

## What does not run yet

`mise run wasm-host:test --all` runs every `tests/*.js` and `tests/*.ts`:
317 of the 318 that `tinyscript run` runs give the same output on
Node.js. The rest:

- regular expressions matched by a load table are refused at compile
  time;
- the call-depth limit (`call-depth.js`: the engine's stack runs out
  first).

## test262

`mise run wasm-host:t262 [--merged] [--core] [path...]` runs test262
twice, and compares each test's outcome. The first run uses
`tinyscript run`, as `mise run t262` does (`test262/run-one.sh`). The
second compiles each test with `--target wasm-host`, with `--link` when
merged, and runs it on Node.js (`tests/wasm-host/t262.mjs`). Both runs
prepare a test the same way: strict mode, the harness files, the skips
of `test262/skips.xml`, and `$DONE` for async tests. A Script's `$262`
comes from `test262/host-262.js`, compiled beside the test with
`compile --script --global`, whose export the host calls before `main`.
Both runs also classify a result the same way.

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

On 2026-12-07 (`main` at 86107c21 and the changes landed with this
text), every directory run.sh runs, split, on Node.js 22:

| | pass | fail | skipped |
|---|---:|---:|---:|
| `tinyscript run` | 41,533 | 3,227 | 7,578 |
| wasm-host, split | 41,535 | 3,225 | 7,578 |

All 41,533 of `tinyscript run`'s passes pass on the engine, and the list
of divergences is empty. Two tests pass only on the engine:
`strict-equals/S11.9.4_A2.4_T1.js` and
`strict-does-not-equals/S11.9.5_A2.4_T1.js`. In `x === (x = 1)` on a
Script's global, the register code reads `x` after the assignment.

The first run found 32 divergences, which are now fixed. 18 were URI
tests that throw tens of thousands of errors in one call: each throw to
the engine lowered the runtime's C stack pointer, until it ran off the
stack. 14 were module tests that read the module's own bindings through
its namespace object, which read the runtime's stale copy of the
module's globals.

## Speed

Median warm milliseconds of one call of `main` (11 runs), on
2026-12-07 (`main` at 4b7480ab), an Intel Xeon at 2.60 GHz (4 CPUs, an
Amp orb), Node.js 26.13.1: `tinyscript run` and QuickJS-ng natively
(`build/benchmark/engines`), the `--target wasm-host` module with
`tinyscript-runtime.wasm` on Node.js (`tests/wasm-host/bench.mjs`), and
quickjs-wasi on Node.js (`bench/quickjs-wasi/run.mjs`).

| Workload | tinyscript (native) | QuickJS-ng (native) | wasm-host (Node.js) | quickjs-wasi (Node.js) |
|---|---:|---:|---:|---:|
| scalar | 1.80 | 7.96 | 0.19 | 15.1 |
| checksum | 0.27 | 0.58 | 0.51 | 1.98 |
| calls | 2.21 | 16.0 | 0.27 | 25.0 |
| reconnect | 9.63 | 38.4 | 0.68 | 48.1 |
| deadline | 2.14 | 7.24 | 0.15 | 10.5 |
| collector | 0.40 | 1.69 | (an exported generator) | (differs) |
| fragments | 0.08 | 0.20 | 0.36 | 0.97 |
| deduplicate | 1.25 | 6.65 | 1.42 | 8.48 |
| offsets | 0.29 | 2.35 | 0.73 | 5.92 |
| recent | 0.24 | 0.96 | 0.56 | 3.04 |
| backlog | 0.39 | 0.65 | 0.87 | 2.20 |
| policy | 0.36 | 0.78 | 0.33 | 2.02 |
| callbacks | 0.41 | 0.89 | 0.46 | 3.37 |
| closures | 0.61 | 0.96 | 0.82 | 3.91 |
| reduction | 0.14 | 0.28 | 0.71 | 0.72 |
| requests | 1.04 | 3.13 | 1.96 | 4.32 |
| telemetry | 0.05 | 0.12 | 0.34 | 0.88 |
| dispatch | 3.56 | 11.9 | 1.96 | 16.3 |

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
`requests` from 2.20 to 1.24 ms. Code whose
work is in other intrinsics (collections, strings) pays a call through
`ta_host_run` per intrinsic and lands between the native interpreter
and quickjs-wasi.
