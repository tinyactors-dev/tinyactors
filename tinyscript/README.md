# Tinyscript

Tinyscript is a JavaScript and TypeScript engine written in freestanding C11. It compiles
strict JavaScript and erasable TypeScript ahead of time to register bytecode, which its
interpreter runs in many small isolated sessions, and to standard WebAssembly for hosts
that bring their own WebAssembly engine.

Both targets use the same [typed machine](docs/machine.md), representation pass and
verification. Bytecode builds write a native [`.tsb` image](docs/native-image.md), not a
WebAssembly wrapper; WebAssembly builds contain compiled code and continuations, not
an interpreter payload. The CLI runs `.tsb` on the register interpreter and `.wasm` on
Wasmtime. The exact resumable fuel and offload contracts below describe the embedded
interpreter; Wasmtime's fuel limit is a trap, not an interpreter `YIELD`.
When `eval` or `new Function` compiles code at run time, the [WebAssembly host](docs/wasm-host.md)
instantiates the new module against the same runtime.

Merged WebAssembly builds carry instruction-free `tinyscript.metadata` for runtime
preparation, not a complete embedded guest module. Hosts pass that section's payload
alone to `ta_tinyscript_program_open`. Inspection instead opens the full merged binary
with `inspection = 1` and uses `tinyscript.relocations` to list its actual relocated guest
bodies under guest function indices. See the [merged format](docs/wasm-host.md#runtime-metadata-and-inspection).

Choose `--target wasm` when the engine should own the synchronous call stack.
Only generators, async functions and top-level `await` need compiled resume states.
Deep non-tail recursion can trap at the engine's stack limit. For instruction-by-instruction
fuel, parking or offload, run bytecode instead, including with the
[`@tinyactors/tinyscript/wasm` interpreter](../tinyscript-napi/README.md).
Rebuild split modules and their runtime together.

- **Conformant.** It passes all 49,697 non-staging in-scope strict-mode test262 tests at
  the pinned commit; 77 more are skipped by policy (sloppy-mode `eval`/`Function` and
  `document.all`).
- **Small sessions.** A session is an isolated realm with its own heap. One million live
  order sessions take 2.4 GB, about 2.3 KiB each, and switching between them round robin
  takes 3.4 µs.
- **Preemptible.** Every run takes a fuel budget and stops with `YIELD` when it is spent;
  the next run continues where it stopped.
- **No ambient I/O.** The library calls no clock, entropy source, output sink or
  transport. The clock, randomness, console, timers and the embedder's own capabilities
  are CBOR frames of the [host protocol](spec/host-protocol.xml), which the host answers:
  sync requests, pipelined async requests and one-way notifications.
- **Offload.** A session, even one paused mid-run or waiting on the host, can be written
  out as bytes, closed, and reloaded into a new session in the same state on an engine of
  the same build.
- **Freestanding.** The library allocates nothing of its own and imports only `memcpy`
  and `memset`: memory comes from caller buffers or an allocator the embedder supplies.

**Documentation:** [tinyscript.tinyactors.dev](https://tinyscript.tinyactors.dev/): the
[embedding guide](https://tinyscript.tinyactors.dev/docs/embedding/), the
[C API](https://tinyscript.tinyactors.dev/docs/api/), the
[host protocol](https://tinyscript.tinyactors.dev/docs/protocol/) and
[test262 results](https://tinyscript.tinyactors.dev/compatibility/).

## Using it

```ts
// orders.ts
type Line = { sku: string; quantity: number; cents: number };

const lines: Line[] = [
  { sku: "tea", quantity: 2, cents: 450 },
  { sku: "mug", quantity: 1, cents: 1200 },
];
const total = lines.reduce((sum, line) => sum + line.quantity * line.cents, 0);
console.log(`ORD-1042: ${(total / 100).toFixed(2)}`);
```

```sh
tinyscript orders.ts                          # ORD-1042: 21.00
tinyscript build -o build/ orders.ts          # build/orders.tsb: bytecode to run or embed
tinyscript build/orders.tsb                   # ORD-1042: 21.00
tinyscript build --target wasm orders.ts      # orders.wasm, for any WebAssembly host (*)
```

(*) Release builds have the WebAssembly runtimes built in; from source, `mise run
wasm-host:build` makes a `tinyscript` that has them.

An embedder opens the bytecode image with `ta_tinyscript_program_open`, a session on an engine,
and calls its exports through [`include/tinyscript.h`](include/tinyscript.h); the
[`examples/aot-server`](examples/aot-server/server.c) program does it in one file.
[`datamodel/datamodel.h`](datamodel/datamodel.h) mounts Tinyscript as the ECMAScript
datamodel of a [TinyActors](../README.md) statechart.

## Building and testing

Needs [mise](https://mise.jdx.dev/), which installs the pinned clang 22, LLVM tools and
sxml from the repository's `mise.toml`, and node for the protocol and suite runners. The
build compiles tinyparse from `../tinyparse` and generates its parsers and tables from
`spec/` and `grammar/` with sxml. The CLI build downloads the pinned Wasmtime C SDK,
checks its SHA-256 digest and links it statically. Neither C library needs Wasmtime.
Other compilers are not tested.

```sh
mise run build             # build/tinyscript, build/libtinyscript.a, build/libtinyscript-runtime.a
mise run test              # the CLI cases, the embedding tests, the protocol vectors, the spec
mise run wasm-host:build   # the CLI with tinyscript-runtime.wasm built in, for build --target wasm
mise run t262 built-ins/Array/prototype/at   # a slice of test262 against test262/expected-failures.txt
```

[`docs/cli.md`](docs/cli.md) is the command-line reference, [`docs/machine.md`](docs/machine.md)
defines the machine contract, and [`docs/compiler.md`](docs/compiler.md) and
[`docs/ir.md`](docs/ir.md) describe its compiler and backends. [`docs/memory.md`](docs/memory.md)
measures a session's bytes, and [`protocol/`](protocol/README.md) is the host protocol's
conformance kit. [`AGENTS.md`](AGENTS.md) says how work lands and [`PLAN.md`](PLAN.md)
tracks the specification's plan.

## License

MIT ([`../LICENSE`](../LICENSE)). Exponentiation and Math's transcendental functions are
adapted from V8's fdlibm ([`LICENSE.fdlibm`](LICENSE.fdlibm)), and the Unicode and CLDR
tables are under the Unicode License v3 ([`grammar/UNICODE-LICENSE.txt`](grammar/UNICODE-LICENSE.txt)).
