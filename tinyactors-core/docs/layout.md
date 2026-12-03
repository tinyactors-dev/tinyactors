# Project layout, build and tooling

Legend: ✅ exists now · ◻ planned (directory/file appears with the
implementation of that layer). Layer dependency rules are in
[architecture.md §1](architecture.md#1-layering-challenged).

```
.
├── mise.toml                  ✅ the tools only this project pins (wasmtime);
│                                 the compiler and binutils are the repository root's
├── mise/
│   ├── core.rb                ✅ the layers (one static lib each, libtinyactors_<layer>.a), the test
│   │                             programs and what they link, the builds (dev: ASan/UBSan · release ·
│   │                             wasi)
│   └── tasks/                 ✅ Ruby file tasks: build, test, w3c, torture, check:*, …
├── AGENTS.md                  ✅ rules for contributors/agents
├── sgconfig.yml               ✅ ast-grep project: the naming lint (`mise run lint`)
│
├── include/                   public ABI — the only headers bindings ever see (<tinyactors/system.h>)
│   ├── tinyactors.h           ✅ umbrella for the freestanding ABI
│   └── tinyactors/
│       ├── types.h            ✅ ta_string_view, ta_bytes, ta_buffer, ta_status, TA_NIL, ta_time, ta_expression, ta_payload, TA_API
│       ├── allocator.h        ✅ ta_allocator: the memory a caller lends the host and the compiler
│       ├── address.h          ✅ tinyactors:// addresses (parse/format)
│       ├── cbor.h             ✅ CBOR: a streaming writer and reader, token lists (ADR 0009, 0010)
│       ├── image.h            ✅ open/verify image, chart/state/event/expression/data lookup
│       ├── datamodel.h        ✅ datamodel vtable, ta_datamodel_environment queries, system variables,
│       │                         event view, null datamodel
│       ├── system.h           ✅ the embedding ABI: layout/init/run/send/resume/effects/inspect/snapshot
│       ├── core.h             ✅ advanced/unstable bare kernel (step function)
│       ├── compile.h          ✅ compiler API (diagnostics, source resolver, manifests)
│       ├── runtime.h          ✅ OS conveniences (malloc, files, resolver, clock, auto-grow)
│       ├── host.h             ✅ host layer: segments sharing a base URI, routing, versions,
│       │                         migrations, sweep, growth, boot, snapshot/restore
│       ├── trace.h            ✅ trace values (IDs, step keys, span IDs, traceparent, generator,
│       │                         sampling) and the trace record schema (ADR 0006)
│       ├── otlp.h             ✅ the OTLP codec: trace records -> OTLP protobuf, and decoding
│       ├── datamodel_ecmascript.h ✅ the ECMAScript datamodel (link libtinyactors_datamodel_ecmascript)
│       └── basic_http.h       ✅ BasicHTTP Event I/O Processor codec
│
├── src/                       internal headers are included path-qualified ("base/pool.h", -Isrc)
│   ├── base/                  freestanding building blocks (§2)
│   │   ├── config.h           ✅ portability macros, TA_ASSERT, ta_pointer_add
│   │   ├── memory.h           ✅ memcpy/memset/memmove builtins, local memcmp (no libc symbols)
│   │   ├── format.h           ✅ decimal numbers and bounded text (ta_format_u64, ta_text); a double and a string as JSON writes them (ta_format_double, ta_format_quoted)
│   │   ├── arena.[ch]         ✅ bump arena + measure mode
│   │   ├── pool.[ch]          ✅ fixed-stride pool, u32 indices, generation handles, lazy init, copy
│   │   ├── slab.[ch]          ✅ page-based half-step size classes (instances, dynamic strings)
│   │   ├── bitset.h           ✅ u32-word bitsets, range masks, next/previous scans
│   │   ├── index_queue.h      ✅ intrusive index FIFO
│   │   ├── heap.[ch]          ✅ 4-ary (due, sequence) heap with removal
│   │   ├── journal.[ch]       ✅ lossy ring of variable-size records (the trace journal)
│   │   ├── address.c          ✅ the address grammar (include/tinyactors/address.h)
│   │   ├── cbor.c             ✅ CBOR: writer, reader, token lists (include/tinyactors/cbor.h)
│   │   ├── cbor_output.h      ✅ CBOR heads written into an output (the host's replies)
│   │   ├── output.[ch]        ✅ bytes into a room grown through a caller's allocator (ADR 0010)
│   │
│   ├── cli/                   freestanding, for the tools: not in a released library
│   │   ├── arguments.[ch]     ✅ a command line read against a program's commands and options
│   │   ├── report.[ch]        ✅ a command's answer as one tree, written as markdown, json or xml
│   │   ├── decimal.[ch]       ✅ a number's text as the nearest double: Go's strconv.ParseFloat, ported
│   │   ├── json.[ch]          ✅ JSON text to one CBOR item and back (RFC 8949, sections 6.1 and 6.2)
│   │   ├── rpc.[ch]           ✅ JSON-RPC 2.0, one message per line: lines, envelopes, responses (tinyactors run)
│   │
│   ├── analysis/              for the tools: not in a released library (tests/unit/test_analysis.c)
│   │   ├── analysis.h         ✅ lint's findings and the shortest path to a state, read from an image
│   │   ├── machine.h, search.c ✅ a chart's configurations: SCXML's entry and exit sets, breadth-first search
│   │   ├── lint.c             ✅ the rules; freestanding, no recursion, arrays in a caller's arena
│   │
│   ├── diagram/               for the tools: not in a released library (tests/unit/test_diagram.c)
│   │   ├── diagram.h, layout.c ✅ a chart as nested boxes and orthogonal routes (scxmljs's layout,
│   │   │                         ported); freestanding, no recursion, arrays in a caller's arena
│   │   ├── svg.[ch]           ✅ the layout drawn as SVG through ta_xml_writer, its stylesheet as data
│   │
│   ├── image/                 shared by compiler (writer) and runtime (reader)
│   │   ├── records.h          ✅ on-disk records, bytecode opcodes, validated view
│   │   ├── image.c            ✅ open + full verification (mutation-tested: test_image.c), public accessors
│   │   └── event_names.c      ✅ event trie lookup (dynamic names -> name id)
│   │
│   ├── trace/                 freestanding trace values and records (ADR 0006); no state
│   │   ├── trace.c            ✅ span IDs, traceparent, the xoshiro256** generator, ratio sampling
│   │   ├── record.[ch]        ✅ the record schema: reserve/commit, walking, bodies, lists, strings
│   │
│   ├── core/                  the kernel: pure resumable step function (§7)
│   │   ├── core_internal.h    ✅ event record, instance/workspace layouts, phases, step contract
│   │   ├── core.c             ✅ phases, selection, conflicts, exit/entry, history, bytecode VM, invoke
│   │   ├── event_pool.c       ✅ refcounted slab strings, event records, event views
│   │   ├── trace_step.c       ✅ the context pool, step records, a step's context for its events
│   │   └── datamodel_null.c   ✅ the SCXML null datamodel
│   │
│   ├── system/                actor VM (§10–§14)
│   │   ├── system_internal.h  ✅ region header, actor/timer/request/effect records
│   │   ├── system.c           ✅ layout/init (one carve function), spawn/reclaim, relocate,
│   │   │                         snapshot/restore, inspection
│   │   ├── schedule.c         ✅ run loop, budgets/quantum, mailbox delivery, inbound send
│   │   ├── route.c            ✅ SCXML I/O processor routing, timers/<cancel>, invoke/done.invoke,
│   │   │                         autoforward, requests, pending spawns
│   │   ├── hibernate.c        ✅ host-driven hibernation: blobs, wake queue → TA_EFFECT_WAKE, CLOCK sweep
│   │   ├── tracing.c          ✅ starting and sampling traces, lifecycle records, the drain API
│   │   └── effects.c          ✅ bounded outbox, lazily materialized effect views
│   │
│   ├── compile/               hosted; allocates through ta_allocator
│   │   ├── compile_internal.h ✅ the compiler's shared state (ta_compiler)
│   │   ├── compile_support.[ch] ✅ chunk arena, vectors, string map, diagnostics, default allocator
│   │   ├── xml.[ch]           ✅ minimal non-validating XML parser (namespaces, CDATA, entities;
│   │   │                         every piece of content in order, for fmt, when asked)
│   │   ├── write.c            ✅ ta_xml_writer: XML from calls, for charts a binding builds and documents fmt writes again
│   │   ├── scxml.c            ✅ SCXML -> records: states, transitions, domains, bytecode, sends,
│   │   │                         invokes, data, delays
│   │   ├── link.c             ✅ string interning, chart queue, event trie, image emission
│   │   └── compile.c          ✅ public API, manifests, self-verification
│   │
│   ├── runtime/
│   │   └── runtime.c          ✅ malloc allocator, files + resolver, clock, grow-by-relocation
│   │
│   ├── host/                  the policy every embedder would rebuild, once (freestanding; its caller's ta_allocator)
│   │   ├── host_internal.h    ✅ host state shared by the host layer's files
│   │   ├── host.c             ✅ segments + session ranges, image copies, cross-segment routing,
│   │   │                         versions and retirement, quantum-bounded migrations, CLOCK
│   │   │                         sweep, growth, boot, whole-host snapshot/restore
│   │   ├── telemetry.c        ✅ the host's OTLP encoder, or the null one (traces, logs, metrics)
│   │   └── request.c          ✅ ta_host_post: the control plane, CBOR messages in JSON-RPC's shape answered by REPLY effects (docs/requests.md); the host's CBOR config (docs/host-config.md)
│   │
│   ├── otlp/                  the OTLP codec (freestanding, one block, relocatable; uses trace + image)
│   │   ├── otlp_internal.h    ✅ the encoder's block, protobuf primitives
│   │   ├── otlp.c             ✅ records -> spans, span events and log records; staging; scopes
│   │   └── decode.c           ✅ OTLP protobuf -> span, attribute, value, event and link views
│   │
│   ├── datamodel_ecmascript/  SCXML ECMAScript datamodel on quickjs-ng; link it like a
│   │   └── datamodel_ecmascript.c ✅ tree-sitter language (include/tinyactors/datamodel_ecmascript.h); no I/O
│   │
│   └── basic_http/            BasicHTTP Event I/O Processor as a transport-agnostic codec
│       └── basic_http.c       ✅ (include/tinyactors/basic_http.h); freestanding
│
├── third_party/
│   ├── quickjs-ng/            ✅ pinned engine sources, patched (mise run vendor-quickjs; no quickjs-libc)
│   └── quickjs.patch          ✅ our patch, applied by vendor-quickjs: a global object per session
│
├── ext/                       optional, separately linked; never required by the core
│   └── datamodel_cgen/        ◻ "C switch" datamodel: expressions compiled to C
│
├── tools/
│   ├── conform/               ✅ ta-conform: the C reference implementation of the conformance
│   │                             suite's driver protocol (../tinyactors-test/docs/driver.md):
│   │                             frames and replies (conform.c), datamodels and images
│   │                             (datamodel.c), the vector methods (vectors.c), scenario.run
│   │                             (scenario.c), w3c.run with a BasicHTTP loopback (w3c.c)
│   ├── lint/rules/            ✅ ast-grep rules (no-retired-abbreviations: the naming lint)
│   ├── torture/               ✅ torture-bench: scenario host (bench.c: systems and their transport, the
│   │   │                         test runtime's `system` I/O processor, scenario switching),
│   │   │                         HTTP+WebSocket server (net.c), event loop (loop.c), scenario
│   │   │                         engine (prelude.js)
│   │   ├── scenarios/         ✅ throughput · tracing · crowd · heavy-data · federation · chaos · capacity ·
│   │   │                         campaign · fit · hibernate · reload
│   │   │                         (charts, scripts, generators, mutations, data)
│   │   └── test/              ✅ JSONL validator + Node WebSocket/dashboard test (`mise run torture:test`)
│   ├── vendor_quickjs.py      ✅ fetch + verify the pinned quickjs-ng release
│   ├── amalgamate.py          ✅ dist/tinyactors.h + dist/tinyactors.c single-file distribution
│   ├── tinyactors/            ✅ the tinyactors command (docs/cli.md): git-style commands over
│   │                             charts, manifests and images, answers in markdown, json or xml,
│   │                             fmt (canonical.c) writing charts again in one layout;
│   │                             platform.c the only file with the C library (tests/unit/test_tool.c);
│   │                             run.schema.json the run protocol's JSON Schema, schema_check.c its
│   │                             checker over tables schema/generate.rb writes into
│   │                             build/<variant>/generated (tests/unit/test_schema_check.c,
│   │                             mise run run:schema); run.c, serve.c, effects.c the run command
│   │                             (serve.h): one host over JSON-RPC, its transcripts in tests/run
│   └── tarun/                 ◻ runner CLI: image + scripted events + simulated time -> trace
│
├── tests/
│   ├── conform/               ✅ batch.rb (ta-conform's posts); run_adapter.rb, the suite's adapter over
│   │                             tinyactors run's JSON-RPC, run as a binding (mise run run:conform)
│   ├── harness/harness.h      ✅ dependency-free test macros
│   ├── run/                   ✅ tinyactors run's transcripts: client and server lines, checked byte
│   │                             for byte (test_tool) and against the schema (run:schema)
│   ├── json/                  ✅ numbers/: numbers' text and the doubles they read as (Go's vectors, hard
│   │                             cases, a sample of parse-number-fxx-test-data); values.txt: the JSON
│   │                             each value of the suite's values.txt writes
│   ├── support/               ✅ datamodel_test (ECMAScript-subset test datamodel) and the W3C tests it
│   │                             does not pass (datamodel_test_w3c_skip.txt), compile/system/file
│   │                             helpers, payloads as text
│   ├── unit/                  ✅ test_{base,image,compile,compile_scale,core,system,scenarios,runtime,e2e,analysis,diagram,tool,
│   │                             datamodel_ecmascript,hibernate,migrate,host,remote,address,cbor,headers,
│   │                             trace,journal,tracing,otlp};
│   │                             test_torture_loop; test_durable:
│   │                             every path out of memory vs. a run that never left it (durability.md)
│   └── fuzz/                  ◻ libFuzzer: image verifier, XML parser, compiler
│
├── bench/                     ◻ micro (selection, VM, pool); macro load lives in tools/torture
│
├── web/torture/               ✅ index.html + home.js: scenario cards; chamber.html + app.js: live
│                                 dashboard (custom elements cloning <template>s, canvas charts,
│                                 WebSocket); tokens.css implements docs/design-system.md
│
└── docs/
    ├── architecture.md        ✅ (§15: implementation status and deviations)
    ├── durability.md          ✅ a session's state, and what each path out of memory keeps
    ├── concurrency.md         ✅ concurrency and parallelism, from one actor to many hosts
    ├── scenarios.md           ✅ (executed by tests/unit/test_scenarios.c)
    └── layout.md              ✅ (this file)
```

## Why these tools

| Tool | Why |
|------|-----|
| **mise** | One pinned toolchain; tasks are Ruby file tasks, and the build is Ruby too (`mise/core.rb` over the repository's `mise/lib/toolchain/`). |
| **clang 22** | The pinned compiler for everything that runs here: the sanitizer build and the tools. |
| **zig cc** | Hermetic cross compiler for the portability matrix (wasm32, musl, macOS, ARM, RISC-V, Cortex-M) from any host, with no SDK installs. |
| **wasmtime** | Executes the wasm32-wasi test build (`mise run check:wasm`). |
| **ast-grep** | Structural search over tree-sitter ASTs. The naming lint is an ast-grep rule (`sgconfig.yml`, `tools/lint/`). Invoke it as `ast-grep` (in orbs `sg` is shadow-utils' group tool). |

## Tasks

| Task | What |
|------|------|
| `mise run build` | every layer, test program and tool (`build/dev`); `--release` for `build/release` |
| `mise run test` | every test program under ASan/UBSan, then the tasks below marked *test*; `--full` adds those marked *full* |
| `mise run lint` | *test* · the naming lint: the rule's tests, then a scan of every C source |
| `mise run check:freestanding` | *test* · prove `base/image/core/system/basic_http` compile and link with no libc for 4 targets |
| `mise run amalgamate` | *test* · `dist/<library>.{h,c}` and `dist/<library>_<platform>.c` for `tinyactors` and `tinyactors_runtime`, each compiled on its own |
| `mise run api [--check]` | *test* · `include/<library>.api.json`, the API descriptions the release and the changelog read |
| `mise run conform` | *test* · the conformance suite (`../tinyactors-test`: protocol vectors, scenarios, W3C IRP) against `ta-conform`: on quickjs-ng in both realms (shared and isolated), and W3C on the test datamodel but for the tests `tests/support/datamodel_test_w3c_skip.txt` names; every case must pass |
| `mise run check:wasm` | *test* · the test programs built for wasm32-wasi, run under wasmtime |
| `mise run torture:test` | *full* · every torture scenario headless, plus the dashboard server test |
| `mise run check:cross` | *full* · every layer, test program and tool cross-compiled for each native release target (macOS included) |
| `mise run torture` | the torture chamber with its live dashboard (release build) |
| `mise run vendor-quickjs` | the pinned quickjs-ng release into `third_party/quickjs-ng` |

## Naming

Names are whole words; the only abbreviation is the prefix.

- **Product name `tinyactors`**: `include/tinyactors/*.h` (umbrella
  `include/tinyactors.h`, included as `<tinyactors/system.h>`), libraries
  `libtinyactors_<layer>.a`, the amalgamation `tinyactors.{c,h}`, header
  guards `TINYACTORS_<PATH>_H`.
- **Symbols**: `ta_` for functions and types, `TA_` for macros and enum
  constants; everything after the prefix is whole words
  (`ta_datamodel_environment`, `TA_EFFECT_SEND`, `ta_shared_string_retain`).
  Kept short: unit and width suffixes (`_ns`, `_ms`, `u32`), `id`, `init`,
  `max`, `info`, `stats`, `config`, standard acronyms (SCXML, HTTP, JSON, XML,
  URI, ABI, UTF8, W3C), loop counters `i`/`j`/`k`.
- **Files** carry no prefix (the directory says where they belong) and are
  included path-qualified: `"base/pool.h"` with `-Isrc`.
- **Fields, parameters and locals** follow the same words: counts are
  `X_count`, `capacity`, `length`, `offset`, self-relative pointers
  `*_relative`; parameters and locals are named after their type
  (`ta_system *system`, `ta_core *core`, `ta_instance *instance`).
- `mise run lint` rejects any declared name (function, parameter, local,
  global, field, type, tag, enum constant, macro) that uses a retired
  abbreviation; the list is in `tools/lint/rules/no-retired-abbreviations.yml`.

## Distribution forms

What is released, and how, is in [distribution.md](distribution.md);
these are the forms the library takes.

1. **Static libraries** — `libtinyactors_<layer>.a`, one per layer.
2. **Amalgamation** — `tinyactors.c`/`tinyactors.h`, vendored by DB extensions (SQLite,
   PostgreSQL), embedded firmware, cgo, Rust `cc`, Python setuptools.
3. **WebAssembly module** — the freestanding layers compiled for
   wasm32 export the same ABI; the effect array is read straight from linear
   memory.
4. **Images** — `.tai` files or `tinyactors compile --emit c` C arrays for ROM/flash.
