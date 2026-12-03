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

A directory defaults to `index.ts` then `index.js`. Directory compilation
resolves explicit relative named imports among its supplied sources. Export a
`main()` function for a numerical program or a `main(args: string[])` function
for command-line arguments. The equivalent JavaScript convention is
`main(args)`. In this profile the arguments can be joined using a literal
separator and passed to `console.log`.

The CLI supplies artifact imports for logging, clock and random. A caller
using another WebAssembly engine supplies those imports with the same
signatures. Logging string imports receive an offset and length in the
artifact's initial data. The C runtime publishes effects and accepts explicit
replies for `Date.now()` and `Math.random()`.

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
and host output. The compiler deliberately restricts argument and return
representations, assignment, lexical shadowing, and decimal literals. The
effect API, WASM loader and interpreter are implemented in freestanding C.
`-g` emits a standard function name section. Source maps and DWARF are
planned. Generators, general objects and collections, general regex APIs,
and an SCXML datamodel adapter are planned.

## Embed

See [the public C header](include/tinyscript.h). The compiler consumes
named source bytes and a scratch region and writes a caller-owned WASM
image. Prepare borrows the image and retains its separate workspace.
Each invocation has its own execution workspace and can share a prepared
module. Fuel counts decoded WASM operations. An invocation that publishes
an effect remains parked until acknowledged. Effect text borrows the
image and remains valid while the image remains live. Clock and random replies carry the request number returned in the outcome.
Wrong or stale replies leave execution parked. The embedder owns all buffers.

## Verify and measure

```sh
make -C tinyscript test
make -C tinyscript bench
```

QuickJS-ng is linked only to the benchmark executable. Both engines compile
the same JavaScript, check the same numerical answer, and time the median of
11 warm executions. The harness reports cold compilation and preparation
separately. The two samples exercise a numeric loop with and without a
helper call. Results describe those workloads and the tested machine. The compiler inlines eligible straight-line scalar
helpers into their callers, removing their WASM call and frame setup.
