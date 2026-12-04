# tinyscript: a standalone component that runs on any WebAssembly engine

**Status:** Sketch (2026-12-04). An outline from a discussion with the
maintainer; nothing here is scheduled. Its claims about outside tools
are marked unverified where they are, and no fresh agent has tried to
refute it yet.
**Touches:** tinyscript (on its `tinyscript` branch: a second lowering
in the compiler, a linker, a WIT writer, the runtime built for wasm32,
a prelude), the root toolchain (`mise.toml` and `Toolchain::Tool` pins
for wasm-tools, wit-bindgen, wasmtime and jco), later the tinyscript
website.
**Not a plan:** ADRs and roadmaps win; tinyscript's plan is
`tinyscript/spec/tinyscript.xml`'s `<plan>`.

## The question

Tinyscript compiles JavaScript and erasable TypeScript to standard
WebAssembly and runs it on its own interpreter, in freestanding C. The
WebAssembly is tinyscript's bytecode: an image imports intrinsics
(`shape_literal`, property dispatch, native methods, strings, BigInt,
the heap) that only tinyscript's runtime provides, and carries custom
sections (`tinyscript.abi`, `tinyscript.layouts`, `tinyscript.dispatch`,
...) that its loader reads. No other engine can run it.

The question, in the maintainer's words: what is the path to WebAssembly
that actually runs in a WebAssembly runtime? Its purpose is **running
the compiled program much faster**, by letting an engine's compiler
(Cranelift, V8, SpiderMonkey) run it instead of the interpreter, and it
may fuse in or assume host interfaces to get there. The dream: take a
program, compile it with tinyscript, and run it under wasmtime, in a
browser through a small JavaScript file, in Node.js, or inside someone
else's application. A WinterTC-compatible web server under
`wasmtime serve` is one example, not the goal.

## Decided so far (the maintainer, 2026-12-04)

1. **A component with a WIT world**, from the start: not a core module
   with an ABI of our own and a `.d.ts`.
2. **A program declares its own host imports** with a `host:` module
   scheme (`import { get } from "host:kv"`), typed by the program's own
   TypeScript declarations.
3. **Tinyscript's own implementations stay inside the module:** URL,
   RegExp, JSON and the rest are the runtime's, compiled in, not
   borrowed from the host.

## Whom it serves, what exists, who pays, what is out

**First, the application developer writing JavaScript or TypeScript**
who wants one artifact that runs fast wherever WebAssembly runs. They
ask: what do I get out, what must the host give it, how much faster is
it than the interpreter? **Then the embedder in another language**
(Rust, Go, Python on wasmtime): the WIT world is their contract, and
their binding generator writes the rest. **Then the web developer**,
who wants an ES module with types.

**What exists:** the compiler's front end and image writer, the
runtime's intrinsics in freestanding C, the interpreter, the CLI
(`tinyscript compile | run | disassemble`). Elsewhere in this
repository, [a system as a WASM module](wasm-modules.md) packs
tinyactors' runtime and images into one module (the interpreter
travels with it), and [compiled charts](wasm-aot.md) lowers a chart's
step to WebAssembly code; both are about tinyactors, not tinyscript.
Outside: StarlingMonkey and ComponentizeJS run JavaScript in a
component by interpreting it with SpiderMonkey compiled to WebAssembly;
Javy does the same with QuickJS. This proposal compiles the program
instead, so the engine's compiler runs it.

**Who pays:** tinyscript's maintainers, in a second lowering beside the
interpreter's (every feature tested on both), a linker and a WIT
writer, the component toolchain pinned and kept portable (root
`AGENTS.md`, "Build scripts work the same on every host"), and a
prelude. **Nothing changes for the embedded profile:** the
interpreter, its images, its fuel, its per-session realms and the
SCXML datamodel stay as they are, with no cost per event or per actor.

**Out of scope:** fuel and resource limits beyond the engine's own
(wasmtime's fuel or epoch interruption); millions of sessions per
process (an instance costs at least a 64 KiB page); host objects held
as `externref` (the DOM, the host's own `Request`); a Wasm GC backend;
the WinterTC surface (a later step, section 6).

## 1. The idea: the interpreter drops out, the runtime stays

An image is already standard WebAssembly; what stops an engine from
running it is its imports. The runtime that satisfies them is
freestanding C, which compiles to wasm32 with the pinned toolchain
(staticjs's site does it with staticjs). So the runtime becomes a
WebAssembly library whose exports are the names an image imports, and
a linker fuses the program's code with it into one module. The
interpreter is not in it: the engine runs the program's code, and the
runtime still serves the intrinsics. What the module then imports is
only what the program needs from the world.

## 2. What an engine does not do that the interpreter does

| The interpreter | In an engine | Standalone mode |
|---|---|---|
| fuel, paused at exact points | not in the specification | none; the engine's own limits |
| a frame parked at an import (a host reply, a yield) | no engine parks a frame | `async` functions and generators lowered to state machines by the compiler, so the only wait is the event loop's, in `wasi:io/poll`; no JSPI, stack switching or Asyncify |
| the collector traces guest frames, conservatively, and moves payloads | the runtime cannot see the engine's locals | collect only when the stack is empty (between macrotasks): a value held across an `await` lives in the state machine's object; shadow-stack spills at allocating calls later, for long loops that allocate |
| custom sections read when an image is prepared | an engine ignores them | resolved by the linker, or written as data the runtime reads at instantiation |
| intrinsics as imports, which an interpreter dispatches anyway | every one an out-of-line call | the second lowering (section 3) |
| exceptions with the standard tag | the same | unchanged (unverified: which wasmtime release has exception handling on by default) |

## 3. A second lowering, for a compiler

Linking alone runs the program on an engine; it does not make it fast,
since every property read, string operation or call through a
function value stays a call into the runtime, and engines do little
inlining across functions (unverified for Cranelift's current
release). The standalone lowering emits the fast paths in line:
property reads guarded by a shape check against the layouts the
compiler already infers (`tinyscript.layouts`), integer and float
arithmetic, array indexing, direct calls; it calls the runtime on the
slow path. One front end, one runtime in C, two lowerings, and a
differential test over the corpus keeping them the same.

## 4. The component's world

The module is wrapped as a component (`wasm-tools component new`, the
runtime's side written with wit-bindgen's C bindings, its
`cabi_realloc` served by the runtime's allocator). The compiler writes
the world from the program:

- **What every program imports** is standard WASI 0.2, the part a
  program uses: `wasi:cli` (stdout, stderr, the environment and
  arguments), `wasi:clocks`, `wasi:random`, `wasi:io` (streams, poll).
  `console` writes to stdout; timers and promises wait in poll. No
  interface of our own.
- **What the program declares** (`host:` modules) becomes an interface
  each, from its TypeScript declarations.
- **What the program exports** becomes an interface, from its exports'
  types; a program with a `main` (the CLI's convention) exports
  `wasi:cli/run`.

Types map one way and refuse what they cannot say:

| TypeScript | WIT |
|---|---|
| `number` | `f64` |
| `boolean` | `bool` |
| `string` | `string` |
| `bigint` | `s64`, refused beyond it (a sketch: or a string) |
| `Uint8Array` | `list<u8>` |
| `T[]` | `list<T>` |
| an object type, an interface | `record` |
| `T \| undefined`, an optional field | `option<T>` |
| a union of string literals | `enum` |
| a discriminated union | `variant` |
| `Promise<T>` (an export) | a call that runs the event loop until the promise settles, so the host sees a synchronous function; WASI 0.3's async functions later |
| `any`, `unknown`, a function, a class instance | refused at compile time, naming the declaration |

An export call drives the loop itself: it runs the function, then the
microtasks and the pending host waits, and returns when its promise
settles. A `wasi:cli/run` program returns when the loop is empty.

## 5. Where it runs

| Host | How |
|---|---|
| wasmtime, and other engines with components | `wasmtime run app.wasm`; an embedder generates bindings from the world (Rust, Go, Python) and provides the `host:` interfaces |
| browsers and Node.js | `jco transpile`: a core module, an ES module of glue and a `.d.ts`, with WASI provided by jco's shims (unverified: which browsers the shims cover, and the size of the glue) |
| engines without components | out of scope at first; a core module with WASI Preview 1 can be added later through the same linker (wazero, WasmEdge, older wasmer: unverified) |

## 6. Later: a server

With `wasi:http`, a WinterTC-style program (`export default { fetch
}`) becomes a component exporting `wasi:http/incoming-handler`, which
`wasmtime serve` runs. The Minimum Common API (`Request`, `Response`,
`Headers`, `URL`, `TextEncoder`, streams, `AbortController`, `crypto`,
timers) would be a prelude written in TypeScript and compiled by
tinyscript, over `wasi:http`, `wasi:io`, `wasi:clocks` and
`wasi:random`; outgoing `fetch` over `wasi:http/outgoing-handler`. The
comparison that matters is StarlingMonkey on the same handler:
requests per second, cold start, memory. Unverified: whether WinterTC
has standardized the `fetch` handler as a server's entry, and how much
of WPT runs outside a browser.

## 7. The steps, each with its gate

1. **The runtime for wasm32 and the linker; a CLI program as a
   component** (`wasi:cli/run`; no generators, no `async`, no
   collection: one arena per run). Gate: every corpus program in that
   profile prints the same under the interpreter and under
   `wasmtime run`.
2. **The second lowering's fast paths.** Gate: the corpus timed against
   the interpreter, QuickJS compiled to WebAssembly and Node.js, side
   by side on one machine (root `AGENTS.md`, "Benchmarks").
3. **Promises, microtasks, `async` and generators as state machines;
   collection at an empty stack.** Gate: the corpus's asynchronous
   programs, the same on both targets.
4. **Exports and `host:` imports in the world**, with the type mapping
   and its refusals. Gate: a program with both, run from a Rust or
   Python embedder on wasmtime and through `jco transpile` in Node.js
   and a browser.
5. **The server** (section 6).

## 8. Open questions

- How cleanly the runtime's objects separate from the interpreter's:
  `libtinyscript.a` links them together today (unverified from the
  code).
- Whether native methods read interpreter frame lanes directly or only
  their import's parameters: the specification says a native call is
  "one statically typed WebAssembly import specialized to that image
  width", which suggests the boundary is already clean (unverified).
- Where on tinyscript's plan the state-machine lowering of generators
  and `async` lands: the plan puts generators ahead of async
  (d-generators-early), and the interpreter parks frames instead.
- How `host:` imports are typed: a declaration file the compile request
  names, or `declare module "host:kv"` in the program.
