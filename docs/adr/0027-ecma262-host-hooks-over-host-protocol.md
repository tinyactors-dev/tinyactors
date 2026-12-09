# ADR 0027: Performant ECMA-262 host hooks over Host Protocol v2

**Status:** Accepted
**Date:** 2026-12-09

## Context and goal

`mise run spec:ecma262` checks all 22 host- and implementation-defined abstract
operations in ECMA-262 against Tinyscript. Twenty are wired into in-engine
behavior or Host Protocol v2 (`console.write`, `clock.now`, `random.next`,
`intl.*`, `timer.*`, `atomics.*`). Two remain on their ECMA-262 specification
defaults:

1. **`HostPromiseRejectionTracker` (27.2.1.9):** called when a Promise rejects
   with no handler (`"reject"`) and when a handler is later attached to a
   previously rejected unhandled Promise (`"handle"`). Tinyscript tracks
   `ta_promise_record.handled` (`src/builtin.h:264`) and preserves it across
   TSOF offload, but never notifies the host.
2. **`HostEnsureCanCompileStrings` (19.2.1.1.1):** lets a host veto dynamic code
   compilation (`eval`, `Function`, `AsyncFunction`, `GeneratorFunction`,
   `AsyncGeneratorFunction`, `ShadowRealm.prototype.evaluate`) with a catchable
   `EvalError`. Today Tinyscript only offers an engine-wide capability switch
   (`compile_cache_bytes == 0`), which stops the run with an uncatchable
   `TA_TINYSCRIPT_UNSUPPORTED`.

Both defaults already conform to ECMA-262. This ADR specifies how to expose
both hooks **without C callbacks and without hot-path overhead**, routing them
exclusively through Host Protocol v2 (`EFFECT` and `NOTIFY`) when an embedder
opts in.

## Whom it serves first, and who pays

- **Serves:** Server and tooling embedders (Node, Rust, Go, Swift, WebAssembly)
  that need unhandled-rejection telemetry or per-call CSP-style vetting of
  dynamic code, and binding authors who should not have to bridge re-entrant C
  callbacks across FFI boundaries.
- **Cost when disabled (default, `host_hooks == 0`):** Zero bytes per Promise
  (`ta_promise_record` stays 80 B on both `x86_64` and `wasm32` using 1 B of
  existing tail padding), zero bytes on `ta_session_kept` (0 B per idle
  session), and one predicted-not-taken branch (`~1` instruction) in
  `ta_promise_conclude`, `ta_promise_then`, `ta_leave_frame`, `ta_unwind`, and
  `ta_compile_source`.
- **Cost when enabled:**
  - `HostPromiseRejectionTracker`: **0 pauses and 0 CBOR bytes** for every
    rejection caught synchronously or within the same microtask turn (99%+ of
    real rejections); **1 batched `NOTIFY`** at the microtask checkpoint only
    when unhandled or late-handled rejections survive the turn. Zero GC
    retention of reported Promises.
  - `HostEnsureCanCompileStrings`: **1 `EFFECT`** on the first compile of a
    `(kind, params, body, realm)` in a session when the host replies `"cache"`
    (or 1 per call for strict per-call vetting), and **0 host round-trips** on
    subsequent warm hits in that session.
- **Out of scope:** Changing the default behavior for existing hosts, altering
  `datamodel/datamodel.c` (which leaves `host_hooks == 0`), vetting static
  bundled modules in `ShadowRealm.prototype.importValue`, or exposing raw JS
  object handles outside the VM.

## Decision

### 1. Opt-in via `ta_tinyscript_engine_request`, zero C callbacks

Add one field to `ta_tinyscript_engine_request` (`include/tinyscript.h:217`):

```c
enum {
    TA_TINYSCRIPT_HOOK_PROMISE_REJECTION = 1u << 0,
    TA_TINYSCRIPT_HOOK_COMPILE_STRINGS   = 1u << 1,
};

/* Inside ta_tinyscript_engine_request: */
uint32_t host_hooks; /* Default 0: spec defaults (no-op / allow). */
```

**Placement and fail-fast checks at `ta_tinyscript_engine_open`:**

- Store the resolved engine-scoped hook flags on `ta_tinyscript_executor`
  **outside** `TA_SESSION_HOT_BYTES` and `offsetof(..., hot.values)` (beside
  `host_packet` in `src/runtime.h:542`, or past `hot.values` if read inline via
  `ta_hot_state`), because `ta_open_state` (`src/realm.c:1003`), `ta_unkeep`
  (`src/realm.c:229`), and `ta_swap_in` (`src/realm.c:760`) zero or overwrite
  the session prefix before `hot.values`.
- Unknown bits in `host_hooks` return `TA_TINYSCRIPT_INVALID`.
- After `ta_host_buffer_bytes` resolves `host_packet` and `host_scratch`
  (`src/realm.c:861-905`), if `host_hooks != 0` and either `host_packet.data ==
  NULL || host_packet.capacity == 0` or `host_scratch.data == NULL ||
  host_scratch.capacity == 0` (including `{NULL, N}` with no allocator), return
  `TA_TINYSCRIPT_INVALID` at `ta_tinyscript_engine_open` instead of failing
  mid-run with `TA_TINYSCRIPT_LIMIT`.
- Setting `TA_TINYSCRIPT_HOOK_COMPILE_STRINGS` with `compile_cache_bytes == 0`
  is allowed (runtime compilation remains `TA_TINYSCRIPT_UNSUPPORTED`).

### 2. `HostPromiseRejectionTracker`: deferred turn-end batching (`promise.rejection`)

#### Why naive synchronous `NOTIFY` fails

Under ECMA-262, `const p = Promise.reject(err); p.catch(handle)` fires
`HostPromiseRejectionTracker(p, "reject")` synchronously inside
`Promise.reject` and `"handle"` on the next line. Pausing for `NOTIFY` inside
`ta_promise_conclude` (`src/promise.c:384`) would encode CBOR and wake the host
twice for every caught rejection and break hosts such as
`datamodel/datamodel.c:773-790` that expect pure Promise code to return
`TA_TINYSCRIPT_DONE`. Following WHATWG HTML (§8.1.7.3.6) and Node.js,
Tinyscript buffers rejections until the microtask checkpoint and notifies only
for rejections that survive the turn unhandled (or are handled in a later turn).

#### Zero-padding layout, weak storage, and O(1) in-turn cancellation

`ta_promise_record` (`src/builtin.h:259`) is 80 B on both `x86_64` and `wasm32`
with 2 B of tail padding after `handled` (offset 77). Place a 1-byte
`uint8_t rejection_state` at offset 78 (**0 bytes added**):

```c
enum {
    TA_REJECTION_NONE     = 0, /* Not tracked, or cancelled before checkpoint. */
    TA_REJECTION_PENDING  = 1, /* Rejected unhandled during this turn. */
    TA_REJECTION_REPORTED = 2, /* "reject" already emitted to host. */
    TA_REJECTION_HANDLED  = 3, /* Late handler attached after "reject". */
};
```

To add **0 bytes to `ta_session_kept`** while surviving `ta_park`/`ta_unkeep`
(`src/realm.c:192-230`) and TSOF offload, store the session's lazy tracker
tuple under an internal key on `TA_WELL_KNOWN_FUNCTION_REGISTRY` (matching
`ta_guest_realms_key` at `src/realm.c:397-406`), allocated only on the first
unhandled rejection:

- `pending` (`TA_OBJECT_ARRAY`): Promise handles that entered
  `TA_REJECTION_PENDING` during the current turn.
- `reported` (`TA_OBJECT_TABLE`, `.weak = true, .mapped = true`): WeakMap from
  Promise handle to its rejection ID stored as a `TA_NUMBER` safe integer
  (`1 .. 2^53 - 1`). Existing `ta_trace_children` (`src/heap.c:210-213`) and
  `ta_sweep_weak` (`src/heap.c:525-533`) already leave keys unmarked and sweep
  collected Promises automatically before handle slots recycle (zero GC
  retention, zero ABA, O(1) lookup/delete, and already serialized by
  `src/offload.c`).
- `late_handled` (`TA_OBJECT_ARRAY` of `TA_NUMBER` IDs): IDs whose Promise
  moved from `TA_REJECTION_REPORTED` to `TA_REJECTION_HANDLED` since the last
  checkpoint.
- `next_id` (`TA_NUMBER`, starting at 1): monotonic counter in the tuple.

Transitions (updating `rejection_state` and `reported` **only after** any queue
append succeeds so `TA_TINYSCRIPT_LIMIT` never leaves half-mutated state):

1. **On `RejectPromise` (`ta_promise_conclude`, `src/promise.c:384`):** When
   `track_rejections` is enabled and `conclusion->rejected && !promise->handled`,
   append the Promise handle to `pending`, then set
   `promise->rejection_state = TA_REJECTION_PENDING`. **Do not pause.**
2. **On `PerformPromiseThen` (`ta_promise_then`, `src/promise.c:361`):**
   - `TA_REJECTION_PENDING` -> set `TA_REJECTION_NONE`. **Cancelled in place in
     O(1); zero `NOTIFY`, zero CBOR, zero pause.**
   - `TA_REJECTION_REPORTED` -> look up its ID in `reported`, append the ID to
     `late_handled`, then remove it from `reported` and set
     `TA_REJECTION_HANDLED`.
3. **Checkpoint flush inside `TA_DRIVER_JOBS` (`TA_JOBS_FLUSH` step):**
   - `ta_leave_frame` (`src/interpreter.c:815`), `ta_unwind`
     (`src/interpreter.c:1266`), and `ta_executor_run_jobs`
     (`src/realm.c:1521`) enter `ta_promise_drain` whenever
     `promise_jobs || promise_draining || has_pending_or_late_rejections` so
     synchronous exports that reject a Promise without queueing jobs still flush.
   - `TA_JOBS_FLUSH` runs inside `TA_DRIVER_JOBS` **before** `ta_driver_return`
     pops the driver frame (so `ta_notified` always resumes onto a valid top
     frame and never underflows `frames[frame_count - 1]` at
     `src/interpreter.c:5962`), and **only when `state->promise_jobs == 0`**
     (never mid-drain when fuel or `drain_heap_limit` stops `ta_promise_next`
     early at `src/promise.c:204`, preventing false positives for queued
     `.catch()` jobs).
   - **Module top-level `await` (`ta_promise_settled`, `src/promise.c:1771-1789`):**
     Mark the internal module-body Promise `handled = true; rejection_state =
     TA_REJECTION_NONE` when reading its rejection (preventing a spurious
     `"reject"` before `TA_TINYSCRIPT_THROWN`), and run `TA_JOBS_FLUSH` before
     entering `TA_TINYSCRIPT_WAITING`.
   - **Exported Promise return exclusion:** Only when `state->promise_draining`
     is true and the kept call outcome has `outcome.has_result && !outcome.thrown`
     (boxing typed object lanes as `ta_executor_read_settled` does at
     `src/realm.c:2522`), if `outcome.value` is *any* Promise (pending or
     already rejected), mark it `handled = true; rejection_state =
     TA_REJECTION_NONE`. Marking pending returned Promises avoids spurious
     `"reject"` notifications if the Promise rejects during a later `run_jobs`
     after another call overwrote `result_bits`. Thrown Promises
     (`throw Promise.reject(x)`) are *not* excluded because `read_settled`
     refuses `TA_TINYSCRIPT_THROWN`.
   - Walk `pending`, skip cancelled entries (`!= TA_REJECTION_PENDING`), assign
     `next_id++`, insert `(promise, id)` into `reported`, promote to
     `TA_REJECTION_REPORTED`, and clear `pending`. If nothing survived and
     `late_handled` is empty, return immediately with **zero `NOTIFY`**.
   - Otherwise emit Host Protocol v2 `TA_WIRE_NOTIFICATION` (`arguments-min="1"
     arguments-max="1"` in `spec/host-protocol-v2.xml` so `uint8_t
     arguments_max` never overflows):

     ```text
     [4, "promise.rejection", [
       [ [id, "reject", reason], [id, "handle"], ... ]
     ]]
     ```

   - **Non-failing reason encoding & chunking:** Encode `reason` without running
     guest getters: CBOR-native values directly; `Error` records as
     `{"name": ..., "message": ...}` (matching `ta_tinyscript_read_exception` at
     `src/realm.c:2473`); any other value via `ta_console_inspect`
     (`src/interpreter.c:651`) with lone UTF-16 surrogates replaced by U+FFFD
     (per `spec/host-protocol-v2.xml:54`), falling back to `"[unformattable]"`
     with zero heap allocation if `ta_console_inspect` hits `TA_TINYSCRIPT_LIMIT`.
     Pack entries up to `host_packet.capacity`, truncating an oversized reason
     string with `"..."`, and keep the batch cursor in `TA_DRIVER_JOBS` locals
     so multi-chunk batches emit across consecutive `NOTIFY` steps and clear
     queues before `ta_driver_return`.

### 3. `HostEnsureCanCompileStrings`: cache-aware `EFFECT` (`compiler.allow`)

`ta_compile_source` (`src/linked.c:1320`) is reached from `eval`, direct
`eval`, `Function`/`AsyncFunction`/`GeneratorFunction`/`AsyncGeneratorFunction`,
`ShadowRealm.prototype.evaluate`, `createRealm().evalScript`, and
`tinyscript:compiler` `compile()`.

When `vet_compile` is enabled:

1. **Pre-compile choke point:**
   - Bypass `ta_eval_shortcut_run` (`src/linked.c:417, 1543`) so `eval("")`,
     `eval("/* c */")`, and `eval("/r/g")` still invoke `compiler.allow`.
   - Do **not** vet `TA_LINKED_KIND_MODULE` (`ShadowRealm.prototype.importValue`
     compiles a static bundled module from `tinyscript.modules`, not a dynamic
     string).
   - Check the session's lazy per-session vetted set (stored in the same
     `TA_WELL_KNOWN_FUNCTION_REGISTRY` tuple, keyed by `(entry->serial,
     guest_realm)`). Keeping cache approvals **per-session** prevents Session A
     (or its `ShadowRealm`) from authorizing dynamic code for Session B on a
     shared `ta_linked_entry`. On a hit, skip the host round-trip and compile /
     link directly.
   - Otherwise, leave `ta_compile_source`'s operands on `state->hot.values`
     (matching `TA_ERROR_PAUSED` at `src/linked.c:1371`, **not**
     `ta_intl_ask_host`/`ta_intl_call_again`, which cannot replay bytecode
     intrinsics or avoid re-running `ToString` on `new Function` arguments),
     set `state->effect_compile_vet = true`, and emit Host Protocol v2
     `TA_WIRE_REQUEST` (`TA_TINYSCRIPT_EFFECT`, `thrown-reply="true"`):

     ```text
     [0, request_id, "compiler.allow", [kind, params, body, realm_id]]
     ```

     with `kind` in `{"compile", "eval", "direct-eval", "function",
     "async-function", "generator-function", "async-generator-function",
     "script", "shadow-realm-eval"}`. For `"direct-eval"`, send `""` as `params`
     (never the internal binding-descriptor string in `first.units`). Encode
     `params`/`body` UTF-8 with U+FFFD replacement for lone UTF-16 surrogates
     (documented as lossy for ill-formed UTF-16, matching
     `spec/host-protocol-v2.xml:54`, avoiding `TA_TINYSCRIPT_UNSUPPORTED`).
     Update `ta_shadow_eval_intrinsic` (`src/shadow-realm.c:184`) to return
     `false` without setting `failed[0]` when `state->hot.status ==
     TA_TINYSCRIPT_EFFECT`.
2. **Host reply semantics (`ta_tinyscript_reply`):**
   - `[2, request_id, true]` -> allow once: set `pending_error = TA_ERROR_PAUSED`
     with a one-shot `compile_vet_approved` flag so `ta_linked_resume` compiles
     under normal fuel accounting on the next `ta_tinyscript_run`.
   - `[2, request_id, "cache"]` -> allow and record `(entry->serial, realm)` in
     the session's vetted set once `ta_linked_resume` builds/finds the entry.
   - `[2, request_id, false]` or `[3, request_id, {"name": "EvalError",
     "message": ...}]` (standard Host Protocol v2 `<error-mapping>`) -> deny:
     pop `ta_compile_source`'s operands plus any caller prefix (`new_target`
     when `TA_LINKED_WORD_NEW_TARGET`, 3 slots for `TA_LINKED_KIND_DIRECT_EVAL`,
     marking `failed[0] = true` for `ShadowRealm.prototype.evaluate`), and
     unwind with a catchable `EvalError` in the running realm.
   - Any other reply value returns `TA_TINYSCRIPT_INVALID` from
     `ta_tinyscript_reply` without mutating state.
3. **Oversized source guard:** If `[kind, params, body, realm_id]` exceeds
   `host_packet.capacity`, `compiler.allow` stops with `TA_TINYSCRIPT_LIMIT`
   before compiling, matching every other host request (`include/tinyscript.h:206`).

### 4. Interaction with TSOF session offload/reload (ADR 0026)

- Bump `TA_OFFLOAD_VERSION` (2 -> 3) to carry `ta_promise_record.rejection_state`,
  the chunked-`NOTIFY` cursor, and `effect_compile_vet` / `compile_vet_approved`
  in `ta_put_promise`/`ta_put_run`.
- The session's rejection tracker tuple lives in the session heap (on
  `TA_WELL_KNOWN_FUNCTION_REGISTRY`), so TSOF offload/reload preserves
  `pending`, `reported` (weak table), `late_handled`, and `next_id`
  automatically. Reloading onto an engine with `track_rejections == false`
  clears the tuple cleanly.
- The per-session `compiler.allow` vetted set is **cleared on reload** (not
  trusted across engine boundaries) so new dynamic compiles re-vet under the
  destination engine's policy. Sessions paused mid-`compiler.allow` `EFFECT`
  offload and reload like any other parked `EFFECT`.

## Trade-offs and alternatives considered

| Alternative | Why rejected |
|---|---|
| **C callbacks on `ta_tinyscript_engine_request`** | Breaks Tinyscript's non-reentrant host-protocol model, forces FFI callback bridging in every binding, and prevents offloading mid-vet. |
| **Synchronous `NOTIFY` inside `RejectPromise`** | Pauses and encodes CBOR on every caught `Promise.reject()`, hurts async throughput, and breaks hosts without a `NOTIFY` loop on pure Promise code. |
| **Engine-wide `vetted_realms` bitmask on `ta_linked_entry`** | `ta_linked_entry` is shared across sessions and programs; a `"cache"` reply in Session A's realm 0 or `ShadowRealm` 1 would bypass vetting for Session B. |
| **Dedicated post-job C query API** | Duplicates Host Protocol v2's `NOTIFY` channel with extra C API and binding wrappers. |

## Verification plan (when accepted)

1. `callgrind:compare` on all 19 workloads with `host_hooks == 0`: **≤ 0.05%**
   instruction delta.
2. `callgrind:compare` on async-heavy workloads (`orders`) with
   `TA_TINYSCRIPT_HOOK_PROMISE_REJECTION` enabled and all rejections caught:
   **0 `NOTIFY` frames** and **< 1%** overhead.
3. Embedding + ASan tests:
   - Caught-in-turn rejection emits 0 notifications; uncaught emits 1 batched
     `"reject"` at turn end; later `.catch()` emits `"handle"` with matching
     ID; GC collects unreferenced reported Promises without leak or ABA;
     `ta_park`/`ta_unkeep` across two sessions on one engine preserves late
     `"handle"` correlation.
   - Exported `async` function rejecting (immediately or after a later
     `run_jobs` when another call ran in between) emits no spurious `"reject"`;
     `throw Promise.reject(x)` still reports; top-level `await` rejection does
     not double-report.
   - `compiler.allow` covers `eval("")` shortcuts, direct `eval` (empty
     `params`), lone UTF-16 surrogates, `ShadowRealm.prototype.evaluate` error
     isolation, and `"cache"` isolation across two sessions on one engine.
   - Offload/reload mid-`compiler.allow` `EFFECT`, mid-chunked-`NOTIFY`, and
     between turns with reported-unhandled Promises.
   - `ta_tinyscript_engine_open` refuses `host_hooks != 0` when resolved
     `host_packet` or `host_scratch` is empty (`TA_TINYSCRIPT_INVALID`).
