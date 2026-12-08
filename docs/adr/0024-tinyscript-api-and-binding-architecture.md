# ADR 0024: Tinyscript's unified embedding API and spec-driven binding architecture

**Status:** Accepted (2026-12-08, maintainer decision). Drafted after auditing
`tinyscript/include/tinyscript.h` and stress-testing both the API design
and full FFI code generation against this repository's history
([ADR 0009](0009-one-host-two-queues.md), `tinyactors-core/docs/boundary.md`).
**Date:** 2026-12-08

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First: the C embedder and the binding author** (Node-API, WebAssembly,
  Swift, and Android/Kotlin, as `d-distribution` plans them). Today
  `tinyscript/include/tinyscript.h` has 41 functions, 34 structs, two
  host-protocol versions, four overlapping ways to run code, and seven
  separate caller-managed scratch-buffer sites. Writing four language
  bindings over that surface would multiply that complexity across four
  ecosystems and guarantee drift.
- **Then: the application developer** embedding untrusted JavaScript or
  TypeScript in Node.js, iOS/macOS, Android, or a browser. They need one
  coherent mental model (`Program`, `Engine`, `Session`, `Step`) with
  idiomatic `async`/`await`, Coroutines, or Promises on top and a manual
  fuel-bounded step loop underneath.
- **Then: tinyscript maintainers**, who need one authoritative API
  contract, one cross-language conformance suite, and generated API
  documentation that cannot drift from the header or the bindings.
- **What already answers parts of this:**
  - `tinyscript/spec/host-protocol-v2.xml`, `spec/host-protocol-generate.xq`,
    and `spec/host-protocol-vectors.xq` already define the wire format,
    generate C/JS constant and state tables, and emit executable protocol
    vectors.
  - `tinyscript/spec/tinyscript.xml` (`<api>`) and `spec/validate.xq`
    already check parts of `include/tinyscript.h`.
  - `mise/lib/c_api.rb`, `mise/lib/api_map.rb`, and
    `tinyactors-napi/tools/parity.mjs` already extract C ABI metadata with
    pinned Clang and check binding surface parity in `tinyactors-core`.
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event, per session | zero overhead; moving host buffers onto `Engine` removes the 48-byte per-session `host_buffers` heap object (`src/realm.c:2826-2843`) |
  | memory | compiler stays separate from `Engine`, so runtime-only hosts (SCXML after attach, mobile apps loading precompiled `.wasm`) pay zero idle compiler memory; `Engine` owns one shared `host_packet` and `host_scratch` (grown via allocator up to a cap, or fixed in workspace) |
  | API surface | consolidates 41 C functions and 2 protocol versions into ~15 `core` operations plus preserved `c-low-level` helpers (SCXML `session_variables` slots, `scripts`/`declare_name`, `record_layout`, `shared_memory`, WASM AOT merge/image tools) |
  | in-repo migration | one breaking pass across `tinyscript/tools/main.c`, `tinyscript/datamodel/datamodel.c`, `tinyscript/tests/embedding/`, and `tinyscript/tools/wasm-runtime/` (allowed pre-1.0 under root `AGENTS.md`) |
  | build & downstream toolchains | adds `tinyscript/spec/api.xml` and `spec/api.xsd` plus `sxml` generators for conformance vectors, constant tables, docs, and lints; downstream C tarballs, amalgamations, SwiftPM, Android CMake, and npm builds require zero `sxml` |
  | per binding | ~450–700 lines of hand-written FFI shim and idiomatic runtime shell per language, plus a ~100-line conformance adapter |

- **Out of scope:**
  - Implementing the Node-API, WebAssembly, Swift, and Android bindings
    themselves (scheduled under `p4-release`).
  - WebAssembly Component Model / WIT worlds for standalone WebAssembly
    components ([`docs/proposals/tinyscript-standalone.md`](../proposals/tinyscript-standalone.md)).
  - Changing `tinyactors-core`'s own `host.h` or `datamodel.h` headers.

## Context

1. **The current C header grew organically and has redundant paths**
   (`tinyscript/include/tinyscript.h`, 576 lines, 41 functions):
   - *Compiling:* `ta_tinyscript_compile` (`:287`), `ta_tinyscript_compile_with`
     (`:284`), and `ta_tinyscript_compile_begin`/`run`/`reply`/`close`
     (`:302-315`) expose two incompatible import-resolution models (a
     synchronous `resolve` callback vs host-protocol v2 `source.read`
     rounds).
   - *Running:* `ta_tinyscript_start_program` (`:341`), `ta_tinyscript_invoke`
     (`:344`), `ta_tinyscript_invoke_values` (`:351`), and
     `ta_tinyscript_open_realm` + `ta_tinyscript_call` (`:388, 461`) overlap,
     and `ta_tinyscript_invocation` conflates one-shot invocations with
     persistent realms (`src/realm.c:1146-1154`).
   - *Scratch buffers and retry loops:* seven calls (`set_host_buffers`,
     `collect`, `write_cbor_slot`, `read_cbor_slot`, `read_globals`,
     `write_globals`, `read_result_cbor`) force callers to supply disjoint
     scratch buffers, and six (`compile`, `prepare`, `read_result_cbor`,
     `read_cbor_slot`, `read_globals`, `disassemble`) return `LIMIT`
     without reporting required bytes, forcing blind doubling loops
     (`tools/main.c:318-327`).
   - *Protocol versioning:* `host_protocol = 0/1/2` (`tinyscript.h:251,
     379-386`) maintains v1 alongside v2 with divergent `collect` view
     lifetimes (`:530-532`), even though `d-host-protocol-v2` already
     plans to drop v1.
   - *Missing and asymmetric controls:* `ta_tinyscript_resume` (`:555-562`,
     `src/realm.c:2992-2999`) accepts only `double number` (generators
     cannot resume with strings, objects, or Error values), and there is
     no explicit `cancel()` (today `ta_between_calls` at `src/realm.c:1299-1323`
     silently abandons `YIELD`/`NOTIFY`/`WAITING` on the next call, while
     a parked built-in `EFFECT` cannot be unwound without closing the
     realm).
   - *Existing parking bug in `ta_park`:* built-in effects (`clock.now`,
     `random.next`, `console.write`) write CBOR into `heap->data + heap->used`
     without advancing `heap->used` (`src/interpreter.c:751-772`), and
     `ta_park` (`src/realm.c:344-353`) writes `TA_SESSION_HOT_BYTES` onto
     that exact offset without clearing `effect.message`. Re-polling
     `run` on a parked session after another session runs hands back
     corrupted bytes or another session's packet.

2. **Verified runtime invariant for mobile and async bindings:**
   `tinyscript/src/` and `tinyscript/include/` contain zero
   `_Thread_local`, `__thread`, or `pthread` calls (`src/atomics.c:8`
   uses only freestanding `<stdatomic.h>`). An `Engine` requires mutual
   exclusion, not OS-thread pinning, so cooperative thread hops in Swift
   Concurrency and Kotlin Coroutines are safe when serialized.

3. **Verified repository precedent on binding code generation:**
   - Pre-ADR-0009 `tinyactors-napi` used ~1,500 lines of Ruby to generate
     ~6,000 lines of C from `surface.json`
     ([`docs/proposals/host-kernel.md`](../proposals/host-kernel.md#L27-L47)).
     [ADR 0009](0009-one-host-two-queues.md#L13-L19) deleted the
     generator and moved bindings to hand-written C shims verified by
     protocol vectors and conformance suites.
   - [`tinyactors-core/docs/boundary.md`](../../tinyactors-core/docs/boundary.md#L212-L213)
     explicitly rejects generating C headers or accessors: every consumer
     of a C header is C (or Clang-imported Swift), so hand-written
     headers checked by ABI rules beat generated ones.
   - Real cross-binding parity drift in this repository has occurred in
     value codecs, error classes, arities, cancellation, and teardown
     order (`tinyactors-napi/tools/parity.mjs` caught 338 differences on
     its first run, `tinyactors-napi/docs/log.xml:1840-1844`) — behavior
     that lives in each language's runtime shell rather than FFI
     signatures.

## Decision

### 1. Consolidate the embedding model around four runtime nouns plus an optional `Compiler`

Every language binding exposes the same four runtime nouns — `Program`,
`Engine`, `Session`, and `Step` — while C (and compilation-capable
bindings) also expose `Compiler` separately from `Engine` so runtime-only
hosts never carry idle compiler memory.

#### Ownership and lifetime contract

| Object | C type | Owner & threading | Lifetime & close order |
|---|---|---|---|
| `Compiler` | `ta_tinyscript_compiler` | Single-caller, transient or reusable; fixed workspace OR `ta_tinyscript_allocator` | Independent of `Engine`; free immediately after compiling if runtime-only |
| `Program` | `ta_tinyscript_program` | Immutable, **thread-safe**, shareable across `Engine`s; own workspace OR allocator (never an `Engine`'s) | Must outlive every `Session` opened from it; owns (or explicitly retains) its `.wasm` image bytes |
| `Engine` | `ta_tinyscript_engine` | **Serialized** (mutually exclusive, not OS-thread-pinned); owns run stacks, compile cache, and `host_packet` + `host_scratch` | Must outlive every `Session` opened on it; `close` returns `INVALID` if any session remains open |
| `Session` | `ta_tinyscript_session` | Owned by one `Engine`, references one `Program`; fixed workspace OR `Engine` allocator with optional `max_heap_bytes` | Closes before its `Engine` and `Program`; runs one call at a time; keeps `time_zone` transitions alive for its life |
| `Step` | `ta_tinyscript_step` | Stack struct returned by `ta_tinyscript_run` | All `ta_tinyscript_bytes` views (`effect.args_cbor`, `thrown`, etc.) are valid **only until the next call on that `Engine`** (any session, `collect` included); `ta_park` clears `effect.message` |

#### C11 surface rules (`include/tinyscript.h`)

- **Naming & arity:** keep whole-word `ta_tinyscript_*` names (never
  `ta_ts_*`) and **at most three parameters** per function, enforced on
  `include/**/*.h` by `tinyscript/tools/lint/rules/at-most-three-parameters.yml`.
- **Single wire protocol:** host protocol v2 (`[0]` sync request, `[1]`
  async request, `[2]` value reply, `[3]` thrown reply, `[4]`
  notification) becomes the sole public wire format; remove `host_protocol`
  version selection and v1 dual-lifetime rules.
- **One unified `Session`:** replace `start_program`, `invoke`,
  `invoke_values`, and `open_realm` with `ta_tinyscript_session_open` +
  `ta_tinyscript_call`. Calls take a request struct accepting either
  direct `cbor_args` (convenient for bindings) OR `values` / `slots`
  (zero-serialization hot path for SCXML and C embedders).
- **Preserve deliberate low-level contracts:** keep `session_variables`
  fixed slots (required for SCXML's 8 B/var layout, `d-session-variables`),
  `scripts` with `declare_name`, `record_layout`, `shared_memory`,
  `time_zone` for synchronous `Date` (`d-date-policy`), `run_jobs`
  (`d-jobs-between-events`), `end_job` (`ClearKeptObjects`), lossless
  UTF-16LE strings with UTF-8 helpers, `read_settled`, `check_syntax`,
  `disassemble`, and WebAssembly AOT merge/image helpers (see
  [ADR 0025](0025-wasm-target-replaces-wasm-host.md) for retiring the old
  unrunnable `--target wasm` and renaming `--target wasm-host` to
  `--target wasm`).
- **Honest globals naming:** keep `ta_tinyscript_read_globals` and
  `ta_tinyscript_write_globals` (do not rename to `snapshot`/`restore`,
  since ES module bindings, session slots, closures, and suspended frames
  are not serialized).
- **Fix the three real gaps:**
  1. `ta_tinyscript_resume` takes a value or CBOR payload (`NEXT`,
     `RETURN`, `THROW`), not only `double`.
  2. `ta_tinyscript_cancel` explicitly unwinds a `YIELD`, `EFFECT`,
     `REQUEST`, `WAITING`, or `SUSPENDED` call (with no guest `finally`
     running; cancelling during module top-level initialization traps the
     session, matching `src/realm.c:1319`).
  3. `ta_park` (`src/realm.c:318-370`) clears `effect.message = {0}` and
     built-in effects write into `Engine->host_packet` instead of the
     uncommitted heap gap.

### 2. Two-tier API in Swift, Android (Kotlin), and Node.js

Every managed-language binding exposes the same four nouns in two tiers:

- **Tier 1 (async high-level API, default for application code):**
  register host handlers (`session.on("method", handler)` and
  `session.onNotify("method", handler)`) and call exports with
  `async`/`await` (Swift), `suspend fun` (Kotlin), or `Promise` (Node.js)
  using a fuel budget and slice size. The binding drives the `Step` loop,
  dispatches sync `EFFECT` and pipelined async `REQUEST` frames, yields
  between fuel slices, and maps cooperative cancellation (`Task` cancel,
  `CancellationException`, `AbortSignal`) to `session.cancel()`.
- **Tier 2 (manual step loop, for schedulers and actor runtimes):**
  `session.startCall(...)` + `session.step(fuel)` returning a native
  discriminated `Step` (`done`, `thrown`, `yielded`, `effect`,
  `asyncRequest`, `notify`, `waiting`, `suspended`) with explicit
  `reply`, `reject`, `resume`, `cancel`, `collect`, and `endJob`.

#### Language-specific invariants each binding enforces

- **Swift (`Tinyscript` Swift package, static XCFramework, zero JIT / App Store safe):**
  - `Program` is `final class Program: @unchecked Sendable` owning an
    immutable copy of its `.wasm` bytes and prepare workspace.
  - `Engine` guards C calls with a synchronous `OSAllocatedUnfairLock` /
    `Mutex` held **only during synchronous C calls**, never across `await`.
    `Session.deinit` acquires that lock synchronously and closes cleanly
    before `Engine.deinit` (avoiding Swift `actor` `deinit` races).
  - `Session` serializes Tier 1 `async call()` through a **non-reentrant
    per-session async FIFO queue**, preventing Swift `actor` reentrancy
    from abandoning a `YIELD`-suspended call (`d-fuel-abandon`) or
    failing with `INVALID` on a parked `EFFECT`.
  - Primary value type is an explicit `JSValue` enum (`undefined`,
    `null`, `bool`, `number`, `string`, `bigInt`, `bytes`, `array`,
    `object`), with optional `Codable` helpers on top (since `Codable`
    collapses `undefined`/`null`/missing keys and Foundation lacks CBOR).
  - `TimeZone` adapter expands DST transitions over a bounded horizon and
    retains the native buffer for the `Session`'s lifetime.
- **Android / Kotlin (`dev.tinyactors.tinyscript`, JNI + `.aar` via GitHub Releases):**
  - Native libraries (`libtinyscript_jni.so` for `arm64-v8a` and
    `x86_64`) link with `-Wl,-z,max-page-size=16384` (16 KB ELF page
    alignment required by Google Play on Android 15+).
  - `Program`, `Engine`, and `Session` implement `AutoCloseable`
    (`use {}`). `Engine` tracks open `Session` handles under its lock so
    `engine.close()` cleanly closes or rejects open sessions before
    `close_executor`. Do **not** rely on `java.lang.ref.Cleaner`
    (unavailable below Android API 33).
  - Same two-layer concurrency model as Swift: short-held `Engine` lock
    during JNI calls only + per-`Session` non-reentrant coroutine FIFO
    queue (avoiding both `Mutex` handler deadlocks and
    `limitedParallelism(1)` reentrancy on `YIELD`).
  - Zero JNI upcalls during `run`: allocator and `SharedArrayBuffer`
    blocks live in C (`malloc`/`free` + C atomic refcount), and host
    effects return to Kotlin after JNI returns. Copy CBOR frames out of
    `host_packet` into a Kotlin `ByteArray` before releasing the engine
    lock (never expose a `DirectByteBuffer` wrapping `host_packet`).
  - JVM `String` (`GetStringChars`/`NewString`) maps directly to
    UTF-16LE `ta_tinyscript_value` with lossless lone surrogates.
  - `ZoneId` adapter (API 26+) expands both `rules.transitions` **and**
    recurring `rules.transitionRules` via `rules.nextTransition(...)` so
    future DST dates stay accurate.
- **Node.js / TypeScript (`@tinyactors/tinyscript`, `napi` + WebAssembly):**
  - Exposes the same four nouns and two-tier API over both `napi` and
    WebAssembly, replacing direct use of `tests/wasm-host/host.mjs`.

### 3. Encode the contract once in `tinyscript/spec/api.xml`; lower selectively with `sxml`

`tinyscript/spec/api.xml` (validated by `spec/api.xsd`, referencing
`spec/host-protocol-v2.xml`) becomes the single declarative contract for:

1. `<objects>` — ownership graph, thread-safety class, close order.
2. `<types>` — enums, option/result records, `step` variants, value model.
3. `<operations>` — receiver, parameters with explicit borrowing
   lifetimes (`for-call`, `until-next-engine-call`, `for-owner-life`,
   `owned`), tier (`core` for every binding vs `c-low-level`), results,
   and status outcomes.
4. `<states>` — valid call/state transitions.
5. `<scenarios>` — language-agnostic behavioral test cases.

#### What is generated vs hand-written

| Artifact | Generated via `sxml`? | Reason |
|---|---|---|
| Cross-language conformance suite (JSON/XML scenarios) | **Yes** | Runs the exact same CBOR, async pipelining, cancellation, fuel-yield, error-location, `timeZone`, and teardown tests against C, Swift, Kotlin, Node, and WASM via ~100-line runner adapters (extends `spec/host-protocol-vectors.xq`). |
| Pure constant, enum, and state-transition tables | **Yes** (checked in + staleness gate) | Small, uniform tables for C, Swift, Kotlin, and JS (extends `spec/host-protocol-generate.xq`). |
| Website `/docs/api/*` and `docs/api.md` reference | **Yes** | Single source of truth for names, options, lifetimes, and errors (extends `spec/cli-docs.xsl` and `/docs/protocol/`). |
| Surface-parity lints | **Yes** (`api.xml` as oracle) | Validates hand-written `include/tinyscript.h` via `spec/validate.xq` + Clang's `mise/lib/c_api.rb` (`tinyscript.api.json`) + `ast-grep`, and checks every binding's public API dump (`.d.ts`, Swift interface, Kotlin API dump, `api-map.md`) against `api.xml`'s `core` tier + explicit allowlist. |
| `include/tinyscript.h` | **No (hand-written)** | Keeps zero-`sxml` source tarballs, amalgamations, and Swift Clang imports clean; matches `boundary.md:212-213`. |
| FFI shims (`tinyscript_jni.c`, `tinyscript_napi.c`, Swift `RawEngine`, WASM bridge) | **No (hand-written)** | Only ~15 `core` operations (~250–500 LOC/binding) with heterogeneous buffer/pinning/vtable rules; directly debuggable with C/Swift compilers and sanitizers. |
| Idiomatic runtime shells (locks, FIFO queues, `async`/`await`, Coroutines, `TimeZone`/`ZoneId`) | **No (hand-written)** | ~150–300 LOC/binding; captures platform-native concurrency and error ergonomics, verified end to end by the generated conformance suite. |

## Pros and Cons

### Consolidated C11 API (`Program` / `Engine` / `Session` / `Step`)

**Pros:**
- Cuts the core embedding surface from 41 overlapping functions down to
  ~15 coherent operations with one way to do each thing.
- Eliminates seven per-call scratch-buffer sites and six blind
  buffer-doubling retry loops for allocator-backed hosts while preserving
  freestanding zero-`malloc` fixed buffers for C/SCXML embedders.
- Fixes a real memory-corruption hazard (`ta_park` overwriting heap-gap
  effect frames) and closes the two biggest functional gaps (`cancel()`
  and non-`double` `resume()`).
- Drops v1 host-protocol baggage before any external binding ships.
- Maps 1-to-1 onto Swift, Kotlin, and Node.js without inventing separate
  concepts per language.

**Cons:**
- Breaking change across every existing in-repo C caller (`tools/main.c`,
  `datamodel/datamodel.c`, `tests/embedding/`, `tools/wasm-runtime/`).
- Moving `host_packet` onto `Engine` makes `Step` byte views invalid
  across *any* call on the same `Engine` (not only the same `Session`),
  so C embedders multiplexing sessions must copy `effect.args_cbor`
  before stepping another session.
- Keeping `c-low-level` features (`session_variables` slots,
  `declare_name`, `record_layout`, `shared_memory`) means `tinyscript.h`
  still carries more than the 15 `core` calls; the `tier` split in
  `api.xml` must stay disciplined so low-level SCXML helpers do not leak
  into Swift/Kotlin/Node.

### Selective `spec/api.xml` lowering (chosen) vs alternatives

| Approach | Pros | Cons |
|---|---|---|
| **`spec/api.xml` + `sxml` oracle, conformance, tables, docs; hand-written FFI & shells (chosen)** | Zero new toolchain deps (`sxml` already pinned); catches real runtime-shell drift via executable conformance tests and parity lints; zero `sxml` required in downstream C/Swift/Gradle/npm builds; matches ADR 0009 and `host-protocol-generate.xq`. | Each new `core` operation requires updating 4 small hand-written FFI files (though CI lints and conformance tests catch any omission immediately). |
| **Full FFI codegen from `spec/api.xml` (generating `tinyscript.h`, JNI C, `napi` C, Swift)** | Adding a simple operation updates all targets from one edit. | Repeats the Ruby generator deleted in ADR 0009; ~3,800–5,600 LOC of XSLT/XQuery meta-code to emit ~1,100–1,750 LOC of heterogeneous FFI; awkward generated-file check-ins for zero-`sxml` mobile/tarball builds; still cannot prevent codec/concurrency/teardown drift in the hand-written shells. |
| **External IDL (WIT / UniFFI / SWIG)** | Community tooling exists for their target ecosystems. | WIT targets WASM Component Model rather than freestanding C11 arenas and native JNI/Swift; UniFFI requires a Rust toolchain; SWIG produces unidiomatic C-shaped APIs and cannot model fuel loops or CBOR value semantics. |
| **No `api.xml` (purely hand-written bindings & docs)** | Zero upfront spec work. | Guarantees API, error, CBOR, and documentation drift across four ecosystems as the API evolves pre-1.0. |

## How the open questions were settled

1. **Raw-WASM / `TA_TINYSCRIPT_I64_VALUE` path:** `include/tinyscript.h`
   carries no i64 value kind. A session opens on any program; an image
   without tinyscript's export ABI takes its arguments only as `values`,
   and the i64 kind stays an internal constant (`src/internal.h`) that
   `tests/embedding/wasm.c` uses.
2. **Android Gradle consumption:** out of scope for the API change; it
   belongs to the `p4-release` bindings work.
3. **Sequencing:** landed on `main` in small commits: the `ta_park` fix,
   `cancel` and value resume; host protocol v1 removed; `spec/api.xml`
   with its schema, lint and generated tables; then the header
   consolidated and every in-repo caller migrated.

Settled while implementing: a program opens through
`ta_tinyscript_program_open` from a fixed workspace or an allocator (the
library sizes the block from the image, so callers have no retry loop);
there is no one-shot invoke helper (`session_open`, `call`, `run`); every
session names an engine; and `collect`, the CBOR slot calls,
`read_result_cbor`, the globals calls and `resume` use the engine's
`host_scratch` instead of a scratch argument. `compile_with` is gone: a
compile request names an optional `compiler`.
