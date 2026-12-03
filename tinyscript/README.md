# Tinyscript

Compile a restricted JavaScript and erasable TypeScript profile to standard
WebAssembly. Run it with the standalone C library or with the hosted CLI.

## Build and run

SXML must be on PATH or supplied as `SXML=/path/to/sxml`. The Makefile builds
tinyparse from the sibling source tree. No external WebAssembly compiler or
runtime is needed.

```sh
make -C tinyscript
tinyscript/build/tinyscript run tinyscript/examples/cli -- hello world
tinyscript/build/tinyscript compile -g --entrypoint index.ts --out /tmp/echo/ tinyscript/examples/cli
tinyscript/build/tinyscript run /tmp/echo/index.wasm -- hello world
tinyscript/build/tinyscript disassemble /tmp/echo/index.wasm
tinyscript/build/tinyscript help
```

A directory defaults to `index.ts` then `index.js`. Both file and directory
entry points load explicit relative named imports on demand. A specifier
must start with `./`, include its `.js` or `.ts` extension, and use ordinary
path segments. Export a
`main()` function for a numerical program or a `main(args: string[])` function
for command-line arguments. The equivalent JavaScript convention is
`main(args)`. In this profile the arguments can be joined using a literal
separator and passed to `console.log`.

The CLI supplies artifact imports for logging, clock, random, and numeric yield. A caller
using another WebAssembly engine supplies those imports with the same
signatures. Logging string imports receive an offset and length in the
artifact's initial data. The C runtime publishes effects and accepts explicit
replies for `Date.now()` and `Math.random()`.

`examples/batches` exports a numeric generator. The C runtime parks the
invocation on `yield` and lets the host choose when and with what value to
resume it. On a conventional WASM host, the `yield_number` import is an
ordinary call whose return value becomes the value of the `yield` expression.

`examples/order-id` runs an anchored ASCII regular expression over
`args[0]`. The compiler constructs a DFA and emits a WASM loop over its
transition table. The image exports memory with a separate read-only input
region from the guest's perspective. A conventional WASM host writes the
little-endian input length at byte 65536 and UTF-8 bytes from 65540 before
calling `main`. The C runtime takes the same bytes from the invocation
request and reads them without copying. This profile supports literals,
positive ASCII classes, selected escapes, simple quantifiers, and an
optional outer noncapturing alternation. Captures, flags, and general
`RegExp` objects are planned.

## Implementation and scope

[The checked specification](spec/tinyscript.xml) inventories the source tree,
dependencies, C API, language features, and standard WASM instructions. It
distinguishes partial implementation, planned work, and deliberate exclusions.
`make spec` validates the XML and writes a readable reference to
`build/reference.md`.

The executable profile includes scalar numbers and booleans, local bindings,
numeric expressions, direct function calls, named imports, if/else, while,
classic for loops, break and continue, and host output. The compiler deliberately restricts argument and return
representations, assignment, lexical shadowing, and decimal literals. The
effect API, WASM loader and interpreter are implemented in freestanding C.
`-g` emits a standard function name section. Source maps and DWARF are
planned. Generator objects and iteration protocols, general objects and
collections, general regex APIs, and an SCXML datamodel adapter are planned.

## Embed

See [the public C header](include/tinyscript.h). The compiler consumes
named source bytes and a scratch region and writes a caller-owned WASM
image. Hosts that compile repeatedly can retain the parsed grammar with
`ta_tinyscript_compiler_init` and `ta_tinyscript_compile_with`. Prepare borrows
the image and retains its separate workspace.
The host can supply all source bytes in the request or provide a resolver
for missing imports. A resolver returns immutable bytes that remain valid
until compilation returns. The compiler asks once per reachable module.
Each invocation has its own execution workspace and can share a prepared
module. Fuel counts decoded WASM operations. An invocation that publishes
an effect remains parked until acknowledged. Effect text borrows the
image and remains valid while the image remains live. Clock and random replies carry the request number returned in the outcome.
Wrong or stale replies leave execution parked. The embedder owns all buffers.

## Verify and measure

```sh
make -C tinyscript test
make -C tinyscript bench
make -C tinyscript callgrind
```

QuickJS-ng is linked only to the benchmark executable. Both engines compile
the same JavaScript, check the same numerical answer, and time the median of
11 warm executions. The harness reports cold compilation and preparation
separately. The samples exercise a numeric loop with and without a helper
call and a branching reconnect policy. The Callgrind target checks the same
answer and collects retired instructions inside each prepared invocation.
It writes the raw profiles
under `build/benchmark/callgrind/`. Set `VALGRIND` to use a specific executable.

The compiler inlines eligible straight-line scalar helpers, removing the
WASM call and frame setup. Preparation resolves locals, constants, and
temporaries for straight-line scalar regions, avoiding operand stack traffic
during execution. See [the benchmark results](bench/RESULTS.md).
