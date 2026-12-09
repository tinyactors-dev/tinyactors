# ADR 0026: Ephemeral session offloading for Tinyscript

**Status:** Accepted
**Date:** 2026-12-09

## Verdict up front

The premise that a Tinyscript session heap is "95% pointer-free raw bytes"
is **false**. Auditing every struct in `tinyscript/src/` shows that a live
session heap is densely populated with native-width C pointers
(`sizeof(void *)`, 8 bytes on `x86_64`/`arm64` vs 4 bytes on `wasm32`),
ASLR-dependent pointers into `Program` and `.rodata`, and ABI padding. A raw
`memcpy` dump cannot survive across processes, restarts, or architectures.

The underlying goal, however, **holds up cleanly**: compact, portable
**ephemeral session offloading** (`ta_tinyscript_session_offload` /
`ta_tinyscript_session_reload`) for suspending trusted sessions beyond
available process RAM is genuinely feasible and **140× to 9,800× smaller**
than `quickjs-wasi`'s `1.31 MiB` raw (`107 KiB` gzipped) snapshot — measured
on this codebase at **~140 B** for an idle counter, **~4.7 KiB** (`1.7 KiB`
gzipped raw) for a 2.4 KiB checkout order with a closure and `Map`, and
**~400–1,100 B** (`263–956 B` gzipped raw) for a mid-call parked generator or
host effect. Two architectural choices Tinyscript already made enable this:

1. Immutable built-in intrinsics live in the shared `Program` image heap
   (`TA_IMAGE_BASE + k`, `src/image.c`), never inside per-session heaps.
2. The compacting collector (`ta_heap_copy_out` / `ta_relocate_object`,
   `src/heap.c:692-934`) already walks and relocates every intra-heap pointer
   across all 17 `ta_object_kind`s.

**Crucial boundary: ephemeral RAM spill, never durability.** An offloaded
session image is strictly bound to one exact compiled `Program` and one exact
`libtinyscript` build — like a swap page or L2 cache entry, never a durable
database record. Embedding the user's compiled `.wasm` Program ROM inside the
offload blob **cannot** make it durable across Tinyscript upgrades, because
runtime-owned built-in bytecode (`builtins-bc.inc`), sequential intrinsic
handle tables (`TA_IMAGE_BASE + k`), native IDs, brand slot layouts, driver
step enums, and `.wasm` `tinyscript.*` section versions all change across
`libtinyscript` releases. To keep callers from accidentally treating offload
images as durable storage, the design enforces ephemerality structurally:

- Ephemeral naming (**`offload` / `reload`**, not `snapshot` / `restore`).
- A dedicated **`TA_TINYSCRIPT_STALE`** status code (distinct from
  `TA_TINYSCRIPT_INVALID` corruption) on any runtime, program, or scope
  mismatch so every caller handles cold-start fallback explicitly.
- An optional 256-bit **`scope_key`** (HMAC-SHA-256 authentication + scope
  binding) in freestanding C11, with hosted language bindings defaulting to a
  **random per-process `scopeKey`** generated at startup so accidental
  database persistence fails on the developer's very first local restart.

**Two-pillar generic Tinyscript model:** For generic Tinyscript applications,
durable state and host value exchange belong strictly to the **Host Protocol**
(plus `ta_tinyscript_call` and `ta_tinyscript_read_result_cbor`, widened to
also cover `SUSPENDED` yielded values and `THROWN` values). **The path to
durability is the same as any normal program:** extract a serializable value
from the old session (via the Host Protocol or an exported function) and start
a new session by passing that value to an entrypoint function, so application
code explicitly owns its durable schema across deploys and upgrades. To make
this ergonomic with zero third-party dependencies, Tinyscript also exposes its
freestanding **CBOR reader/writer and host-protocol frame helpers** directly
in the public C API (`ta_tinyscript_cbor_*`). Session offloading handles only
**temporary RAM evacuation** of live VM heaps. The `c-low-level`
`read_globals` / `write_globals` and `read_cbor_slot` / `write_cbor_slot`
family stays out of the general Tinyscript offloading and value-exchange
story.

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First: the application developer and capacity planner** running
  multi-tenant hosts, AI agent loops, workflow engines, or long-lived
  per-user JS/TS sessions whose working set exceeds available process RAM.
  Today, sessions holding closures, class instances, `Map`/`Set`, `Date`,
  `RegExp`, `TypedArray`, cyclic graphs, ES module bindings, or suspended
  generators must stay resident in RAM or hand-serialize every value manually.
- **Then: the operator**, who needs tiny, predictable swap blobs (~0.14–5 KiB)
  in local tmpfs/NVMe, compressed RAM, or same-deploy ephemeral caches (Redis,
  memcached), with instant `TA_TINYSCRIPT_STALE` rejection on deploys and
  runtime upgrades instead of silent corruption.
- **Then: the C embedder and binding author** (Node-API, Swift, Kotlin,
  WebAssembly from [ADR 0024](0024-tinyscript-api-and-binding-architecture.md)),
  who get one freestanding C11 offload/reload mechanism with a clean,
  non-durable contract and an explicit separation from durable host-protocol
  state.
- **What already answers parts of this:**
  - Host protocol v2 (`request` / `requestAsync` / `notify`) plus
    `ta_tinyscript_call` and `ta_tinyscript_read_result_cbor` already handle
    durable state, host I/O, and cross-version value exchange.
  - `ta_heap_copy_out` and `ta_relocate_object` (`tinyscript/src/heap.c:692-934`)
    already enumerate every live object and intra-heap pointer.
  - `ta_park` (`tinyscript/src/realm.c:310-365`) already separates resting
    session state (`ta_session_kept`) from active call-stack state
    (`ta_frame`s + `hot.values`).
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event, per idle session | **zero bytes and zero instructions** (no new fields on `ta_tinyscript_session`, `ta_object`, or `ta_record`; only one 32-byte `program_hash` and `image_abi_hash` computed once in `ta_tinyscript_program_open`) |
  | `ta_tinyscript_program_open` | one linear SHA-256 pass over the `.wasm` image bytes (~10–50 µs for typical 50–300 KiB images) + 32 bytes stored on `ta_tinyscript_program` |
  | offload / reload CPU | O(live objects + live bytes + parked frames); reload verifies the SHA-256 / HMAC-SHA-256 tag, rebuilds `ta_ordered_table` hash buckets, and restores any runtime-constructed `RegExp`s |
  | library code size & maintenance | **~800–1,100 LOC** freestanding C11 for trusted/HMAC-authenticated offload (+ ~600 LOC if full O(N) untrusted-blob validation is chosen), zero external dependencies, tree-shaken when unused |
  | C11 API surface | +2 functions (`ta_tinyscript_session_offload`, `ta_tinyscript_session_reload`), +2 request structs, +1 flags enum, +1 status code (`TA_TINYSCRIPT_STALE`); every function respects the ≤3-parameter rule |
  | per language binding | ~60–100 lines of FFI shim if placed in `spec/api.xml`'s `core` tier, plus a default per-process random `scopeKey` from the OS CSPRNG |

- **Out of scope:**
  - **Durability across Tinyscript runtime upgrades or Program deploys:**
    explicitly rejected by design (see "Why heap offloading cannot be a
    durability mechanism" below). Durable state goes through the Host
    Protocol (or explicit versioned exports).
  - **Persisting `SharedArrayBuffer` memory:** shared blocks are host-owned
    and shared across threads (`d-shared-memory`); sessions holding live
    shared blocks refuse offloading.
  - **Bundling runtime-compiled (`eval` / `new Function` / `ShadowRealm`)
    code in v1:** explicitly refused in v1 with a clear diagnostic, with the
    v2 bundling design documented below.
  - **Persisting external host handles** (open sockets, OS timers, in-flight
    HTTP connections behind `pending_requests`): the host owns external I/O.

## Codebase audit: every struct, pointer domain, and trap

Auditing `tinyscript/src/runtime.h`, `builtin.h`, `collection.h`,
`collection.c`, `heap.c`, `realm.c`, `image.c`, `object.c`, `property.c`,
`prepare.c`, `driver.c`, `promise.c`, `linked.c`, `builtins.c`,
`builtin-regexp.c`, `regexp-vm.c`, `builtin-typedarray.c`,
`builtin-collection.c`, `builtin-iterator.c`, `builtin-intl.c`,
`builtin-fetch.c`, `fetch.c`, `builtin-temporal-zone.c`, `shadow-realm.c`,
`native.c`, `timers.c`, and `interpreter.c` classifies every piece of session
state into four exhaustive buckets.

### 1. Derived or cached pointers (never serialized; rebuilt on restore)

These raw pointers exist in RAM for execution speed and are 100%
reconstructible from canonical IDs or values on restore:

| Struct & field | Location | Why it does not go on the wire |
|---|---|---|
| `ta_key.tail.data` (in `ta_record_shape.keys[]`, `ta_ordered_table.entries[]`, `ta_record.pair/pairs`) | `collection.h:10`, `object.c:583-629` | Points into 5 different memory domains (session string buffer, BigInt limbs, `program->data`, `ta_builtins_module.data`, static `.rodata` tables like `ta_field_names`/`ta_well_known_symbols`, or linked image data). Canonically identified by `(key.type, key.value)` via `ta_make_key`. |
| `ta_string_box.units.data` (`TA_INDICES_STRING`) | `builtin.h:372-383`, `heap.c:768-773` | Points to `box->immediate`, a session string buffer, `program->data`, `ta_builtins_module.data`, or `.rodata`. Reconstructed from `box->ordinary.primitive` (`TA_STRING`). |
| `ta_byte_box.bytes.data` (`TA_INDICES_BYTES` / `TA_INDICES_BIGINT`) | `builtin.h:387-398`, `builtin-typedarray.c:229-236` | Equals `store_buffer->data + box->offset` for heap-backed `ArrayBuffer`s (`TA_OBJECT_STRING`). Reconstructed after bounds-checking `offset + byte_length <= store->length`. |
| `ta_ordered_table.buckets` | `collection.h:62-75` | Pure hash index over `entries[0..used-1]`. Dropping `buckets` saves `4 B * capacity`, eliminates hash-bucket corruption attacks, and guarantees deterministic output. **Important:** `ta_ordered_table.ordinals` and `last_ordinal` are **not** purely derived — see Trap 4 below. |
| `layout_buckets[]`, `layouts_indexed`, `iterator_result_layout` | `runtime.h:417, 425`, `realm.c:2765-2779` | Derived lookup caches over live `TA_OBJECT_LAYOUT` handles; rebuilt on restore (or lazily on first lookup). |
| `hot.override_mask` | `image.c:89-96` | 64-bit bloom mask rebuilt from `overrides` via `ta_load_override_mask`. |
| `TA_WELL_KNOWN_REGEXP_CACHE` (entire cache, including `TA_REGEXP_PLAIN_EPOCH` and `TA_REGEXP_BUILTIN_EPOCH`) | `builtin-regexp.c:12-22, 1775-1793` | Pure runtime cache mixing engine `field_epoch` values and compiled RegExp VM bytecode. Cleared to `0` on snapshot/restore (see Trap 3 below). |

### 2. Intra-heap graph pointers (canonicalized to handle IDs / inline sub-records)

Every live handle `1 .. object_count` in the session handle table
(`ta_object`, 24 B on `x86_64`, `builtin.h:496-532`) and every session root
in `ta_session_kept` (`runtime.h:634-650`) and `ta_tinyscript_session`
(`runtime.h:657-669`) carries only intra-heap pointers or integer handles:

- **Session header & root arrays:** `well_known[program->image.session_well_known_count]`,
  `slots[slot_count]` (`ta_binary64`), `globals[program->mutable_globals]`
  (`ta_binary64`), `kept.root` (1 bit: `program->image.root` vs session COW
  override copy handle, `heap.c:899-903`, `image.c:161`), `kept.symbols`
  (optional `Symbol.for` `ta_ordered_table`), semantic flags (`started`,
  `fresh`, `host_globals`, `has_result`, `has_read_only_fields`,
  `has_guest_accessors`, `builtins_patched`, `has_proxies`,
  `has_prototype_proxies`, `has_read_only_index` — **never** the raw
  `kept.flags` byte, which mixes semantic bits with non-portable allocation
  flags `TA_KEPT_WORKSPACE`/`TA_KEPT_PACKED`, `realm.c:157-160`),
  `hot.program_array_prototype` (`builtin.h:628`), `effect.request`
  (`runtime.h:379`, checked on `reply`/`resume` at `realm.c:3000, 3009`),
  `kept.{overrides, nonextensible_natives, layout_head, kept_head,
  next_request, result_bits, result_number, result_type, status,
  initializing, read_only_mask}`.
- **All 17 `ta_object_kind` variants (`builtin.h:496`):**
  - Pointer-free inline kinds: `TA_OBJECT_SYMBOL`, `TA_OBJECT_CELL`,
    `TA_OBJECT_WEAK_REF`, `TA_OBJECT_ACCESSOR`, `TA_OBJECT_FREE`,
    `TA_OBJECT_NAMESPACE`, `TA_OBJECT_PROXY`.
  - Heap-pointed payload kinds: `TA_OBJECT_BIGINT`, `TA_OBJECT_STRING`
    (multiple string handles can prefix-share one `ta_buffer`,
    `heap.c:710-721`; serializing each handle's UTF-16LE slice directly
    breaks sharing safely and avoids aliasing validation complexity, or an
    optional buffer table can deduplicate shared prefixes),
    `TA_OBJECT_TABLE` (carrying `{mapped, weak, dense, properties}`,
    entries, and `last_ordinal` + `ordinals[0..used-1]` whenever
    `ordinals != NULL`), `TA_OBJECT_ARRAY` (carrying `{length,
    nonextensible, length_read_only, has_own_accessors, descriptor_log,
    concat_high, prototype}` plus embedded `elements`), `TA_OBJECT_ITERATOR`,
    `TA_OBJECT_CLOSURE`, `TA_OBJECT_LAYOUT`, `TA_OBJECT_BOUND_FUNCTION`,
    and `TA_OBJECT_RECORD` (carrying `ordinary.{error, boxed, raw_json,
    brand, regexp}`, `record.{identity, prototype, indices, field_count,
    nonextensible, has_own_accessors, builtin_namespace, is_prototype}`,
    fields/shape/table, and brand extension; note COW copies of image
    records preserve `identity = TA_IMAGE_BASE + k`, `image.c:160`).
  - **Verified pointer-free built-in brands:** `TA_BRAND_NONE`,
    `TA_BRAND_DATE`, `TA_BRAND_COLLECTION` (`Map`/`Set`/`WeakMap`/`WeakSet`),
    `TA_BRAND_FINALIZATION` (wraps a `WeakMap` of unregister tokens,
    `builtin-collection.c:545-624`, no C finalizer pointers),
    `TA_BRAND_PROMISE`, `TA_BRAND_REGEXP` (program offset, or runtime
    `RegExp` serialized as `(pattern_string, flags)` and recompiled on
    restore — see Trap 3), `TA_BRAND_ARRAYBUFFER` (when `!shared`),
    `TA_BRAND_DATAVIEW`, `TA_BRAND_DOMEXCEPTION`, `TA_BRAND_URL`,
    `TA_BRAND_URLSEARCHPARAMS`, `TA_BRAND_TEXTENCODER`,
    `TA_BRAND_TEXTDECODER`, `TA_BRAND_TEMPORAL`, `TA_BRAND_INTL` (and the
    Intl locale cache stored as plain JS records under
    `TA_NATIVE_INTL_LOCALE_DATA` in `TA_WELL_KNOWN_FUNCTION_REGISTRY`,
    `builtin-intl.c:354-371`), `TA_BRAND_DISPOSABLE`,
    `TA_BRAND_ASYNC_DISPOSABLE`, `TA_BRAND_HEADERS`,
    `TA_BRAND_ABORTCONTROLLER`, `TA_BRAND_ABORTSIGNAL`,
    `TA_BRAND_PAIRS_ITERATOR`, `TA_BRAND_REQUEST`, `TA_BRAND_RESPONSE`,
    `TA_BRAND_EVENTTARGET`, `TA_BRAND_EVENT`, `TA_BRAND_MESSAGECHANNEL`,
    `TA_BRAND_MESSAGEPORT`, `TA_BRAND_ITERATOR_HELPER`,
    `TA_BRAND_SHADOW_REALM` (guest realms live in a plain JS array under
    `ta_guest_realms_key()` = `-0.5` in `TA_WELL_KNOWN_FUNCTION_REGISTRY`,
    `realm.c:395-715`, though any code evaluated inside a `ShadowRealm`
    produces `TA_LINKED_FLAG` closures — see Trap 1).
  - **Branded records with sub-pointers:** `TA_BRAND_GENERATOR`
    (`ta_generator_record.{frame, async_state}`, `builtin.h:205-211`), where
    `ta_generator_frame` holds `(function, position, local_count,
    value_count, linked, slots[])` and `ta_async_generator_state` holds pure
    values/handles.
  - **Non-serializable kind:** `TA_OBJECT_SHARED` (Trap 2).

### 3. Immutable `Program` and precompiled built-in references

These raw pointers cross from the session into the immutable `Program` or
static `ta_builtins_module`, so they encode as `(domain, index)` pairs and
are bounds-checked on restore:

- **`ta_record.compact.shape` (`builtin.h:116`):** points to one of three
  domains: (1) a session `TA_OBJECT_LAYOUT` (`identity` in
  `1 .. object_count`), (2) an image-heap `TA_OBJECT_LAYOUT` (`identity` in
  `TA_IMAGE_BASE + 1 .. TA_IMAGE_BASE + image.count`, if a shaped image
  record is COW-copied via `ta_writable_image_record`, `image.c:125-162`),
  or (3) `program->literal_layouts[idx]` (`identity == 0x80000000 | idx`,
  `prepare.c:417`).
- **`ta_frame.function` (`runtime.h:302`) and `ta_generator_frame` (`builtin.h:176-187`):**
  exactly five possible targets exist in the engine (note that
  `ta_executor_run` at `interpreter.c:5957-5974` only executes register
  bytecode `fn->bc != NULL` beside drivers and bridges):
  1. `&program->functions[idx]` (`idx < program->function_count`, `fn->bc != NULL`)
  2. `&ta_builtins_module.functions[idx]` (`TA_BUILTINS_FLAG` / `TA_GENERATOR_BUILTINS`, `builtins.c:25-47`, `fn->bc != NULL`)
  3. `&ta_driver_function` (`driver.c:28-47`, 6 driver kinds: `JOBS`, `RESOLVE`, `ASYNC`, `AWAIT`, `ASYNC_GENERATOR`, `REPLAY` — all 8 driver locals are verified pointer-free tagged values/numbers, including `TA_DRIVER_REPLAY` at `native.c:1398-1405`, with `(kind, step)` encoded as validated integers on the wire rather than raw `double`)
  4. `&ta_bridge_function` (`linked.c:194-217`, whose `locals[0]` holds raw `(uintptr_t)state->module` — safe to encode as a 1-bit domain when `program` or `ta_builtins_module`, refused when a `ta_linked_instance`)
  5. `&linked_instance->module.functions[idx]` (Trap 1).
- **`TA_OBJECT_CLOSURE.function`:** `program` function table index, or
  `TA_BUILTINS_FLAG | idx` (whose last cell stores `guest_realm`,
  `builtins.c:25-47`), or `TA_LINKED_FLAG | idx` (Trap 1).
- **`TA_OBJECT_NAMESPACE`:** `namespace_index < program->namespace_count`.
- **String / RegExp image literals:** `program->data` offsets and static
  `TA_BUILTINS_LITERAL_BASE` (`0x7F000000+`, `d-bc-builtins`).

### 4. Concrete traps uncovered in the codebase

| # | Trap | Exact location | Why it breaks naive snapshots | Proposed handling |
|---|---|---|---|---|
| 1 | **Runtime-compiled code (`eval` / `new Function` / `ShadowRealm` / `tinyscript:compiler`)** | `linked.c:149, 161-166, 217, 638-640`; `prepare.c:417` | A linked closure splits a **raw 64-bit `ta_linked_instance *` pointer across its last two `uint32_t cells[]`** (`function & TA_LINKED_FLAG`). Its literals carry dynamic engine-local `literal_base >= TA_LINKED_BASE` (`0x60000000`) assigned sequentially per `Engine`. Active bridge frames store `(uintptr_t)state->module` in `locals[0]`. Its `literal_layouts` reuse `0x80000000 \| idx` identities, colliding with `program->literal_layouts`. | **v1:** Refuse (`TA_TINYSCRIPT_UNSUPPORTED`, reason `"runtime-compiled code"`) if any live object, key, shape, or frame references a linked instance (after GC, so dead `eval` closures do not poison the session). **v2 path:** see section below. |
| 2 | **`SharedArrayBuffer` / `TA_OBJECT_SHARED`** | `builtin.h:527`; `builtin-typedarray.c:230`; `runtime.h:648` | `TA_OBJECT_SHARED` holds a raw host-owned `ta_tinyscript_shared_block *` shared across threads; views over it store `bytes.data` pointing directly into `block->data`. Note also that `kept.has_shared` is **sticky** (never cleared after GC sweeps the last SAB). | Refuse (`TA_TINYSCRIPT_UNSUPPORTED`, reason `"shared memory"`) if any **live** `TA_OBJECT_SHARED` handle remains after compaction (strictly cleaner than checking sticky `has_shared`, while matching `d-shared-memory`). |
| 3 | **Runtime RegExp VM bytecode, `hot.pending`, & engine `field_epoch` in `TA_WELL_KNOWN_REGEXP_CACHE`** | `builtin-regexp.c:12-22, 828-873, 1775-1793`; `regexp-vm.c:177, 318, 331, 416-419, 462`; `realm.c:789` | Three traps live together in `RegExp`: (a) `TA_WELL_KNOWN_REGEXP_CACHE` stores `Engine->hot.field_epoch` in `TA_REGEXP_PLAIN_EPOCH`/`TA_REGEXP_BUILTIN_EPOCH` (false epoch match on a fresh engine); (b) `TA_REGEXP_RUNTIME \| handle` stores raw compiled RegExp VM bytecode in a heap string, and `regexp-vm.c` executes bytecode PCs, capture slots, and class ranges with **no bounds checks** (arbitrary OOB read/write on crafted snapshots); (c) `hot.pending` (`TA_ERROR_PAUSED` mid-RegExp fuel pause) stores backtrack tuples where `TA_FRAME_TRAIL` writes `state->slots[frame[1]] = frame[2]` unchecked (`regexp-vm.c:416-419`). | Never serialize `TA_WELL_KNOWN_REGEXP_CACHE` (reset to `0` on restore). Serialize runtime `TA_BRAND_REGEXP` objects as `(source_string, flags)` and recompile on restore via `ta_regexp_compile` (guaranteed valid bytecode!). If `hot.pending != 0` (`TA_ERROR_PAUSED`), either refuse in v1 (`TA_TINYSCRIPT_UNSUPPORTED`, `"paused regexp"`) or validate every backtrack tuple and recompile its pattern before resume. |
| 4 | **`ta_ordered_table.ordinals` & live `Map`/`Set` iterators** | `collection.c:158-191`; `builtin-iterator.c:66, 179-180` | Unlike `buckets`, `table->ordinals` and `table->last_ordinal` are **live semantic state** whenever any `TA_OBJECT_ITERATOR` is iterating that `Map` or `Set` (`ta_table_advance` dereferences `table->ordinals[slot]` without a `NULL` check, and deletion + reinsertion produces non-contiguous ordinals). Dropping `ordinals` crashes or corrupts live iterators. | Drop and rebuild `buckets` only; serialize `last_ordinal` and `ordinals[0..used-1]` whenever `table->ordinals != NULL` (tables never iterated have `ordinals == NULL` and pay 0 bytes). |
| 5 | **`ta_executor_collect` silently abandons `TA_TINYSCRIPT_WAITING` sessions** | `realm.c:1271-1279, 2855-2861` | `ta_executor_collect` explicitly guards `YIELD`, `EFFECT`, `NOTIFY`, and `SUSPENDED`, then falls through to `ta_between_calls` for `TA_TINYSCRIPT_WAITING`, which calls **`ta_abandon`** and wipes the waiting top-level-await frames! Calling `ta_executor_collect` directly inside `session_offload` would silently destroy a `WAITING` session. | Prerequisite fix in `realm.c:2856`: add `state->hot.status != TA_TINYSCRIPT_WAITING` to `ta_executor_collect`'s preserved-call check so collecting (and offloading with `ALLOW_PENDING`) never abandons a waiting module start. |
| 6 | **Active call frames & host-coupled `pending_requests`** | `runtime.h:302-318, 368-435`; `realm.c:310-365, 2969, 3000` | When not `ta_at_rest`, a session carries parked `ta_frame`s (raw `function`, `locals`, `segment_end`), `hot.values`, `fuel_credit`, `call_overflow`, `guest_realm`, `promise_jobs`/`promise_head`/`promise_draining`, `effect.request`, `hot.pending_error`, and effect continuation fields (`pending_intrinsic`, `effect_truth_result`, `effect_result`, `effect_date_result`, `effect_intl_result`, `effect_atomics`, `resume_kind`). Note `TA_SESSION_REST_BYTES` also includes `external_call` (`runtime.h:435`) and `TA_SESSION_HOT_BYTES` includes `error_message` (`builtin.h:614`), neither of which is serialized. Meanwhile, `pending_requests` (`fetch`, `setTimeout`, `requestAsync`, `Atomics.waitAsync`) and an active `EFFECT` hold **host-side request IDs** whose external timers/sockets do not exist in another process unless reconciled by the host. | Separate **self-contained states** (idle, queued `promise_jobs`, `SUSPENDED` generator exports, `YIELD`) from **host-coupled states** (`EFFECT`, `NOTIFY`, `WAITING`, or non-empty `pending_requests`). Refuse host-coupled states by default (`TA_TINYSCRIPT_INVALID`) unless the caller opts in via `TA_TINYSCRIPT_OFFLOAD_ALLOW_PENDING`. |
| 7 | **Host-borrowed session inputs & engine-owned `thrown` location** | `runtime.h:383-384, 391, 469-478, 660`; `tinyscript.h:368-373, 476-486` | `session->time_zone` is host-borrowed (`d-date-policy`, not session state). If `fresh == true`, `input` and `cli_arguments` are borrowed from the initial `session_request` and not yet consumed by module start. `Engine->thrown` (file/line/column of last exception) lives on `Engine`, not `Session`. | `restore` takes a fresh `const ta_tinyscript_time_zone *` (same as `session_open`). Snapshotting a `fresh` session whose `input`/`cli_arguments` are non-empty refuses (`INVALID`); `read_exception` after restoring a `THROWN` session still reads `name`/`message` from the heap, with `file = ""` and `line = column = 0` (already documented in `tinyscript.h:480`). |
| 8 | **Writable linear memory (`memory_writable`)** | `runtime.h:178`; `realm.c:93, 1000`; `wasm.c:762`; `interpreter.c:5957-5974` | Normal Tinyscript JS/TS bytecode programs have `memory_writable == false` (0 bytes of linear memory), and `ta_executor_run` already rejects raw-WASM functions without `tinyscript.bc` (`interpreter.c:5957-5974`). | Keep the optional `HAS_LINEAR_MEMORY` flag only if a future `tinyscript.bc` module uses writable linear memory (zero bytes and zero checks for all JS/TS sessions today). |

## Real measured sizes (spike on `libtinyscript.a`)

Measured on `x86_64` Linux (Clang 22 `-O2`, `sizeof(void *) == 8`) against
`libtinyscript.a` on `main` using a standalone C harness
(`.amp/in/orb-backup/snap_measure.c`):

### Observed struct sizes (`x86_64`)

| Struct | Size (B) | Pointer / derived overhead |
|---|---:|---|
| `ta_object` (handle slot) | 24 | 8 B pointer payload (for pointed kinds) + 2 B padding |
| `ta_record` | 64 | 8 B `shape`/`table`/`pairs` + 8 B `overflow` + `ta_key` (40 B) |
| `ta_key` / `ta_key_entry` | 40 / 48 | 8 B `tail.data` pointer + 4 B `hash` + padding (reconstructible from `type` + `value`) |
| `ta_ordered_table` | 64 | 4 × 8 B pointers (`values`, `entries`, `buckets`, `ordinals`); `buckets` adds `4 B * capacity` (`ordinals` is `NULL` unless iterated, else `8 B * capacity`) |
| `ta_array` / `ta_record_shape` / `ta_closure` | 88 / 24 / 16 | Embedded table / trailing `ta_key[]` / trailing `cells[]` |
| `ta_frame` / `ta_generator_frame` | 40 / 24 | `ta_frame`: 3 × 8 B raw pointers (`function`, `locals`, `segment_end`) |
| `ta_session_kept` / `ta_tinyscript_session` | 112 / 184 | `TA_SESSION_HOT_BYTES = 144 B`, `TA_SESSION_REST_BYTES = 368 B` (512 B total when parked) |

### Snapshot size comparison across representative workloads

Each session ran `ta_tinyscript_collect` before inspection. `raw_live` is
`kept + well_known + slots + globals + payload_used + handles + parked`.
`canonical_wire` is the derived size of the canonical pointer-free binary
format (dropping raw pointers, `ta_key.tail.data`, hash `buckets`, struct
padding, `TA_SESSION_HOT/REST` caches, and free handle slots; keeping
`ordinals` only on iterated tables).

| Scenario | Resident RAM | Raw live heap | Raw live (`gzip -6`) | Canonical wire (uncompressed) | vs `quickjs-wasi` raw (`1.31 MiB`) | vs `quickjs-wasi` gz (`107 KiB`) |
|---|---:|---:|---:|---:|---:|---:|
| **A. Counter order session** (`let count = 0`, 1 `inc(1)` call) | 1,288 B | 188 B | 45 B | **~140 B** | **~9,800× smaller** | **~2,430× smaller** |
| **B. Checkout order (~2.4 KiB JSON) + closure (2 cells) + 8-entry `Map`** (83 live handles, 20 line items) | 14,384 B | 9,608 B | 1,730 B | **~4,738 B** | **~290× smaller** | **~63× smaller** |
| **C. Mid-call `SUSPENDED` nested `yield*` payment workflow** (1 parked frame, 22 locals, 12 handles, generator frame) | 5,376 B | 4,316 B | 956 B | **~1,108 B** | **~1,240× smaller** | **~115× smaller** |
| **D. Mid-call parked host `EFFECT` payment call** (`request('psp.charge', ...)`, 2 parked frames, 20 locals, 1 handle) | 1,280 B | 1,124 B | 263 B | **~402 B** | **~3,417× smaller** | **~417× smaller** |

Notes from the spike:
- Scenario A's `Program` image heap holds 131 shared intrinsic objects
  (`STRING=49`, `ARRAY=1`, `RECORD=54`, `ACCESSOR=27`, 0 `LAYOUT`) — zero
  of them appear in any session snapshot.
- In Scenario B, 22 of 30 live records use `program->literal_layouts`
  (`shape->identity & 0x80000000`), so each record serializes as a 4-byte
  layout index plus its field values (no repeated property names).
- In Scenarios C and D, canonicalization cuts the parked overhead by ~3.9×
  and ~2.8× respectively because `TA_SESSION_HOT_BYTES + TA_SESSION_REST_BYTES`
  (512 B of executor caches and raw pointers) collapses to ~48 B of canonical
  fields.

## Decision

### 0. Ephemeral RAM spill, never a durability mechanism

**Why heap offloading cannot be durable — even if it embedded the Program `.wasm` ROM:**

A tempting question is whether embedding the compiled `.wasm` Program image
("ROM") inside an offloaded session blob could turn session offloading into
a durable storage format so callers never need to keep source code or handle
upgrades. Checking the codebase shows this **cannot work** across
`libtinyscript` upgrades:

1. **Runtime-owned tables live in `libtinyscript`, not in the user `.wasm`:**
   - Precompiled built-in bytecode (`builtins-bc.inc` -> `ta_builtins_module`,
     `src/builtins-bc.c:1-5`, `builtins.c:28-61`) — any closure with
     `TA_BUILTINS_FLAG` or built-in string literal encodes offsets into
     `libtinyscript`.
   - Sequential intrinsic handles (`TA_IMAGE_BASE + k`, built by
     `ta_build_intrinsics`, `src/image.c:214-262`, `builtin-function.c:726-743`)
     — even an empty session or `{}` references `TA_IMAGE_BASE + k`
     prototypes; adding a single built-in method shifts every later handle ID.
   - Native function IDs (`TA_NATIVE_*`, `builtin.h:704`, baked into user
     bytecode), `ta_brand` internal array widths (`fetch.c:15-23`,
     `builtin-intl.c:31-41`, `temporal.h:46-48`), and private driver step
     enums (`native.c:1101`, `promise.c`).
2. **Even the `.wasm` Program ROM itself is not stable across runtime upgrades:**
   `src/wasm.c:811-940` strictly checks `tinyscript.*` custom section
   versions (`tinyscript.bc` v1, `tinyscript.functions` v1–2,
   `tinyscript.dispatch` v1–4) and refuses unknown `tinyscript.*` sections
   (for example, `tests/images/native-ids.wasm` already fails to load on
   `main`).
3. **Bloat and frozen bugs:** Embedding a 50 KiB – 2 MiB Program ROM inside
   every 140 B – 5 KiB session offload destroys the 100×–10,000× size
   advantage (for user-program rollouts on an unchanged runtime, storing
   `.wasm` separately content-addressed by `program_hash` is strictly better)
   and traps existing sessions on old, unpatched user code forever.

**How the design structurally discourages database abuse (not just a doc warning):**

Because developers *will* store any opaque `"snapshot"` blob in Postgres or
S3 unless the API makes the contract unmistakable, ADR 0026 combines four
structural guardrails:

| Guardrail | Mechanism | What it prevents |
|---|---|---|
| **1. Ephemeral naming** | Name the C API `ta_tinyscript_session_offload` / `ta_tinyscript_session_reload` (not `snapshot` / `restore`). | Removes the mental model of a durable backup or archive. |
| **2. Dedicated `TA_TINYSCRIPT_STALE` status** | Add `TA_TINYSCRIPT_STALE` to `ta_tinyscript_status` (distinct from `TA_TINYSCRIPT_INVALID` corruption) for any `format_version`, `runtime_abi_hash`, `program_hash`, or `scope_key` mismatch. | Forces every caller and binding to write a cold-start / durable-recovery branch for upgrades and deploys, rather than treating staleness as an unexpected crash. |
| **3. Optional 256-bit `scope_key` (HMAC-SHA-256)** | C11 stays freestanding (no OS CSPRNG in `tinyscript/src/`): callers may pass a 32-byte `scope_key` to `offload` and `reload` (`NULL` = unkeyed SHA-256 integrity). | Simultaneously binds the blob to a caller-chosen lifetime (process-local OR deploy-wide) **and** cryptographically authenticates the blob against tampering in Redis/disk/swap. |
| **4. Random per-process default `scopeKey` in hosted bindings** | Node, Swift, Kotlin, and Python bindings (which have OS CSPRNG) generate a **random per-process `scopeKey`** at startup by default, with an explicit opt-in `scopeKey` parameter for multi-worker fleets or mobile background cache. | Accidental database persistence breaks loudly on the developer's very first local restart, while deliberate same-deploy Redis handoff, multi-thread worker pools, mobile backgrounding (iOS Jetsam / Android LMK), and pre-warmed post-init templates still work cleanly via opt-in `scopeKey`. |

### 1. Wire format: canonical pointer-free binary, never a raw heap dump

Choose a **canonical, little-endian, pointer-free binary format** over a
same-architecture raw heap dump:

| Property | Canonical pointer-free binary (chosen) | Raw heap dump + pointer fixup table |
|---|---|---|
| Cross-architecture (`x86_64` ↔ `arm64` ↔ `wasm32`) | **Yes** (same wire bytes everywhere) | **No** (pointer width, alignment, padding differ) |
| Offload size | **~2×–3.9× smaller** (no pointers, padding, hash buckets, free slots, or executor caches) | Larger; carries dead hash buckets and 8 B pointers |
| Determinism & hygiene | **Bit-for-bit deterministic** (no ASLR addresses, uninitialized padding, or host-endian BigInt limbs) | Leaks host ASLR addresses unless scrubbed |
| Implementation effort | ~800–1,100 LOC (trusted/authenticated) or ~1,400–2,000 LOC (full untrusted validator) | ~700–1,000 LOC, plus fragile raw-struct alignment hazards |

#### Offload layout

```text
Header (fixed, little-endian):
  magic[4]             = "TSOF"
  format_version       = uint16 (1)
  flags                = uint16 (HAS_PARKED_FRAMES | HAS_PENDING_REQUESTS | HAS_LINEAR_MEMORY | HAS_MAC)
  runtime_abi_hash[8]  = uint64 (build-time + ta_build_image structural ABI digest)
  program_hash[32]     = SHA-256 of the compiled .wasm image bytes
  slot_count           = uint32
  mutable_global_count = uint32
  session_wk_count     = uint32
  object_count         = uint32 (highest live handle id; handles keep stable ids)
  live_object_count    = uint32
  live_payload_units   = uint32 (arch-independent sizing hint, never a hard cap)

Session scalar state:
  status, result_type, pending_error
  semantic_flags (started | fresh | host_globals | has_result |
    has_read_only_fields | has_guest_accessors | builtins_patched |
    has_proxies | has_prototype_proxies | has_read_only_index)
  result_bits (canonical NaN), result_number (canonical NaN), next_request,
    effect_request, initializing, read_only_mask, program_array_prototype
  root_handle (0 = program->image.root, else session handle of COW override)
  overrides, nonextensible_natives, kept_head, promise_jobs, promise_head,
    pending_requests, promise_draining, call_overflow, guest_realm, fuel_credit
  effect continuation fields (when HAS_PARKED_FRAMES):
    pending_intrinsic, effect_truth_result, effect_result,
    effect_date_result, effect_intl_result, effect_atomics, resume_kind
  well_known[session_wk_count] (TA_WELL_KNOWN_REGEXP_CACHE always written as 0)
  slots[slot_count], globals[mutable_global_count]
  symbols table (if non-NULL): entry count + canonical (key, value) pairs

Objects section (handles 1 .. object_count):
  Sparse encoding of live handles (free slots omitted and linked onto
  free_head on reload). Each handle encodes:
    kind, nonextensible, kept_next, and kind-specific canonical payload:
    - STRING: length + UTF-16LE bytes
    - BIGINT: sign + limb count + little-endian uint32 limbs[]
    - TABLE: {mapped, weak, dense, properties, has_ordinals}, entries[],
             optional (last_ordinal + ordinals[0..used-1])
    - ARRAY: {length, nonextensible, length_read_only, has_own_accessors,
              descriptor_log, concat_high, prototype} + elements table
    - RECORD: {identity, prototype, indices, field_count, nonextensible,
               has_own_accessors, builtin_namespace, is_prototype,
               ordinary.{error, boxed, raw_json, brand}},
              fields (shape-ref + values, or 1/2 pairs, or table),
              brand extension (runtime RegExp stored as pattern + flags,
              never raw RegExp VM bytecode)
    - CLOSURE: (domain, fn_idx, cells[])
    - BOUND_FUNCTION: (target, receiver, properties, arguments[])
    - LAYOUT: (parent, keys[])
    - ITERATOR, SYMBOL, CELL, WEAK_REF, ACCESSOR, NAMESPACE, PROXY

Parked execution section (present iff HAS_PARKED_FRAMES):
  active_module_domain (program | builtins)
  value_count + values[value_count]
  frame_count + frames[frame_count]:
    (fn_domain, fn_index, position, generator, value_base, truth_result,
     return_mode, guest_realm, live_local_count, locals[0..live_local_count-1])
    - For ta_driver_function frames: (driver_kind, driver_step) encoded as
      uint8 + uint32 rather than raw double in locals[0].
    - For ta_bridge_function frames: locals[0] encoded as 1-bit module_domain
      (program | builtins).
    - Constants in locals[fn->const_base .. fn->frame_width - 1] are NEVER
      stored; reload restores them directly from fn->constants.

Linear memory section (present iff HAS_LINEAR_MEMORY):
  pages + pages * 65536 raw bytes (unused for standard JS/TS sessions).

Integrity trailer (32 bytes):
  HMAC-SHA-256(scope_key, header..end) when scope_key != NULL (HAS_MAC set),
  else SHA-256(header..end).
```

#### Complete runtime & program fingerprinting

- **`program_hash` (32-byte SHA-256 over the `.wasm` image):** computed once
  during `ta_tinyscript_program_open` and stored on `ta_tinyscript_program`.
  `reload` rejects any mismatch with **`TA_TINYSCRIPT_STALE`** (`"program
  changed"`).
- **`runtime_abi_hash` (64-bit digest):** must cover **every** runtime-owned
  table that a serialized handle or frame indexes — not just `builtins-bc.inc`
  and top-level enums. Specifically, combine:
  1. A build-time hash over `builtins-bc.inc` and the runtime ABI headers/tables
     (`ta_object_kind`, `ta_brand`, `ta_driver_kind`, private driver step
     enums in `promise.c`/`native.c`, `TA_NATIVE_*`, `TA_WELL_KNOWN_*`,
     `TA_FIELD_*`, `TA_REQUEST_*`/`TA_RESPONSE_*`, `ta_intl_kind`,
     `ta_temporal_kind`, and `regexp.h` opcodes).
  2. A structural digest of `program->image` computed once at the end of
     `ta_build_image` in `ta_tinyscript_program_open` (hashing the handle
     count and `(kind, brand)` sequence of every `TA_IMAGE_BASE + k` object),
     guaranteeing that even adding one built-in method in `builtin-*.c`
     shifts the digest and returns `TA_TINYSCRIPT_STALE` cleanly.
- **`format_version`:** mismatch returns **`TA_TINYSCRIPT_STALE`**.
- **Keyed `scope_key` mismatch (`HAS_MAC`):** a blob offloaded with a
  different `scope_key` (or `HAS_MAC` flag mismatch) returns
  **`TA_TINYSCRIPT_STALE`** when a key is supplied and the header matches, or
  `TA_TINYSCRIPT_INVALID` on unkeyed SHA-256 corruption.

### 2. Runtime-compiled code (`eval` / `new Function` / `ShadowRealm`)

| Option | Behavior | Trade-off |
|---|---|---|
| **v1: Refuse live linked code cleanly (recommended for v1)** | After compaction, if any live closure (`TA_LINKED_FLAG`), generator frame (`linked < 0`), bridge frame, `ta_key` / `TA_STRING` (`>= TA_LINKED_BASE && < TA_BUILTINS_LITERAL_BASE`), or shaped record (linked `literal_layouts`) references a `ta_linked_instance`, `offload` returns `TA_TINYSCRIPT_UNSUPPORTED` with reason `"runtime-compiled code"`. Sessions that called `eval` transiently and dropped the resulting functions **succeed** after compaction. | Keeps v1 simple, zero coupling to `Engine->compile_cache`, zero compiler dependency in runtime-only hosts (`libtinyscript-runtime.a`). Blocks offloading sessions that retain live `new Function` closures (e.g. Zod v4 JIT validators if held across idle turns). |
| **v2: Bundle linked modules + remap `literal_base`** | Append a `LinkedModules` section holding each reachable `ta_linked_instance`'s compiled bytecode image and original `literal_base`. On reload, load each linked module into the target `Engine`'s compile cache (requires `compile_cache_bytes > 0`), allocate a fresh `new_base`, and rewrite every `TA_LINKED_FLAG` closure's raw instance pointer, linked literal offset, and linked `literal_layouts` pointer. | Fully reloads Zod v4 JIT closures and live `ShadowRealm`s while keeping `d-transparent-compiler` intact. Adds ~500–800 LOC and requires an allocator + compile cache on the reloading `Engine`. |

### 3. Trust model, integrity checks, and non-adversarial hazards

Because offloading is scoped to **trusted host-produced swap data** (never
untrusted user input), there are two concrete validation levels:

#### Option A (recommended for trusted offload): Authenticated/checksummed reload + mandatory non-adversarial guards (~800–1,100 LOC total)

Reload verifies the 32-byte SHA-256 or HMAC-SHA-256 trailer first, rejects
stale `format_version` / `runtime_abi_hash` / `program_hash` with
`TA_TINYSCRIPT_STALE`, and checks stream cursor bounds. Even on 100% trusted,
validly checksummed blobs, our adversarial review found **five non-adversarial
failure modes** that reload **must** still handle explicitly:

1. **Complete `runtime_abi_hash`** (including the `ta_build_image` intrinsic
   handle digest above) so a rebuild never silently misinterprets a
   `TA_IMAGE_BASE + k` handle or driver step.
2. **Host/Engine configuration differences** between offload and reload:
   validate `request->slot_count` (when nonzero), enforce
   `frame_count <= engine->frame_limit` (`max_call_depth`, `tinyscript.h:202`),
   handle `ta_push_frame == NULL` as `TA_TINYSCRIPT_LIMIT`, and check buffer
   overlap.
3. **Strict transactional rollback on `TA_TINYSCRIPT_LIMIT`:** reloading a
   valid blob into a smaller workspace or allocator ceiling can fail mid-way
   (heap growth, hash-bucket allocation, `ta_regexp_compile`). Reload must
   release every temporary block and leave `engine->realms` and
   `engine->current` completely unchanged on failure (never leaking blocks or
   wedging `ta_tinyscript_engine_close` at `realm.c:1060`).
4. **Cross-architecture determinism & engine-local cache hygiene:**
   - Compute target heap sizing from the **reloading architecture's** actual
     struct sizes (never trust a 32-bit `wasm32` byte hint as a hard cap on
     64-bit `x86_64`/`arm64`).
   - Encode `ta_bigint.limbs` explicitly little-endian (`object.c:626`).
   - Canonicalize non-tagged hardware NaNs (`0xfff8...` vs `0x7ff8...`,
     `interpreter.c:2125-2128`) to `0x7ff8000000000000` on wire encode/decode.
   - Always clear `TA_WELL_KNOWN_REGEXP_CACHE` on reload (`Engine->hot.field_epoch`
     is engine-local, `builtin-regexp.c:12-22`), and recompile runtime
     `RegExp`s from `(source, flags)` (or validate via existing
     `ta_regexp_program_check`, `regexp-vm.c:761`).
5. **Debug/CI structural assertions:** run full invariant checks under
   `#ifndef NDEBUG` / sanitizer builds so any encoder/decoder bug fails
   immediately in CI rather than causing delayed heap corruption.

**Security boundary under Option A:** Accidental corruption (truncation, bit
flips, stale deploys) is caught 100% deterministically. Passing a 32-byte
`scope_key` (default in managed bindings) also blocks adversarial tampering
in shared caches (Redis, disk) with HMAC-SHA-256 — without maintaining a
600-LOC per-brand validator table. Only an unkeyed blob crafted by an active
attacker who already owns the host's trusted store can trigger C UB.

#### Option B (untrusted-blob hardening, +~600 LOC + fuzzing): Full O(N) self-validating decoder

If Tinyscript must guarantee C memory safety even on **unauthenticated,
hostile blobs** (without HMAC), the decoder additionally enforces every
invariant our adversarial audit found across ten C modules (`builtin.h`,
`realm.c`, `image.c`, `object.c`, `property.c`, `interpreter.c`, `driver.c`,
`native.c`, `builtin-regexp.c`/`regexp-vm.c`, `builtin-typedarray.c`,
`builtin-iterator.c`, `builtin-fetch.c`/`fetch.c`, `builtin-intl.c`,
`builtin-temporal-zone.c`) plus permanent ASan/UBSan fuzzing:

- **Acyclicity & zero-fuel DoS prevention:** 3-color cycle check over all
  `prototype` (`property.c:60-68`) and `bound.target` (`native.c:63`) edges;
  reconstruct `free_head` and `layout_head` (`parent.count < count`);
  validate `kept_head`/`kept_next` acyclic.
- **Unchecked-slot roots:** validate `overrides` (`!dense && mapped` table
  mapping valid image IDs to matching session kinds), `pending_requests`,
  `nonextensible_natives`, `promise_jobs` (`promise_head <= used`),
  `call_overflow`, `root_handle`, and `well_known[]` handle kinds.
- **Per-brand & buffer bounds:** exact `(brand, indices) -> (boxed, size)`
  table (`builtin.h:537-551`); `compact.overflow` power-of-2 capacity
  (`property.c:1248`); TypedArray/ArrayBuffer/DataView alignment and store
  bounds (`builtin-typedarray.c:229, 279, 317`); dense minimum widths on
  `TA_BRAND_REQUEST` (`>= 14`), `TA_BRAND_RESPONSE` (`>= 8`),
  `TA_BRAND_PAIRS_ITERATOR` (`>= 3`), `TA_BRAND_INTL`, `TA_BRAND_ITERATOR_HELPER`,
  and `Temporal` zone tables; strictly ascending `ordinals <= last_ordinal`;
  iterator receiver kinds (`builtin-iterator.c:152-180`); generator frame
  bounds (`interpreter.c:505-546`); always recompile runtime `RegExp`s from
  `(source, flags)`.
- **Parked `ta_frame` safety:** `position < fn->bc_count` and
  `bc[position].opcode != TA_BC_FAR_TARGET` (`interpreter.c:5895`); valid
  prior call/suspend op with `dst < fn->frame_width` (`interpreter.c:3955`);
  `value_base >= 1` for `TA_RETURN_SAVED`/setter modes (`interpreter.c:802-812`);
  validated driver `(kind, step)` and `TA_DRIVER_REPLAY` `window` array size
  (`native.c:1249-1262`).

### 4. Proposed C11 API, concepts, and lifetimes

Following [ADR 0024](0024-tinyscript-api-and-binding-architecture.md) and
the ≤3-parameter rule (`tinyscript/tools/lint/rules/at-most-three-parameters.yml`),
offloading introduces **no new runtime noun** — only two operations on the
existing `Program` / `Engine` / `Session` model plus one status code:

```c
/* Added to ta_tinyscript_status:
 *   TA_TINYSCRIPT_STALE — offload image was produced by a different Program,
 *   a different libtinyscript build/ABI, an incompatible format version, or
 *   a different scope_key. Callers must fall back to cold-starting the
 *   session from durable application state (e.g. via the Host Protocol). */

typedef enum {
    /* Default (0): compact first, allow idle sessions (DONE, THROWN, or
     * initialized with no active call), queued promise_jobs, SUSPENDED
     * generator exports, and YIELD fuel pauses (except paused RegExp);
     * refuse host-pending states (pending_requests non-empty, EFFECT,
     * NOTIFY, WAITING). */
    TA_TINYSCRIPT_OFFLOAD_DEFAULT = 0,
    /* Opt in to offloading sessions with active EFFECT / NOTIFY / WAITING
     * or non-empty pending_requests. The host must reconcile its own pending
     * request IDs across reload. */
    TA_TINYSCRIPT_OFFLOAD_ALLOW_PENDING = 1u << 0,
    /* Skip the pre-offload compaction pass (useful for fixed-workspace
     * hosts whose engine scratch cannot hold a compaction plan; dead
     * objects remain in the offload image). */
    TA_TINYSCRIPT_OFFLOAD_NO_COLLECT = 1u << 1,
} ta_tinyscript_offload_flags;

typedef struct {
    uint32_t flags; /* Bitmask of ta_tinyscript_offload_flags. */
    /* Optional 32-byte key (HMAC-SHA-256) binding the offload image to a
     * caller-chosen lifetime (process-local random key OR same-deploy fleet
     * key) and authenticating it against tampering. NULL uses unkeyed
     * SHA-256 integrity. Borrowed for this call only. */
    const uint8_t *scope_key;
    /* Optional UTF-8 diagnostic buffer filled on TA_TINYSCRIPT_UNSUPPORTED
     * (e.g. "shared memory", "runtime-compiled code", "paused regexp").
     * NULL if not wanted. */
    ta_tinyscript_buffer *refused;
} ta_tinyscript_offload_request;

/* Serialize a session's complete live state into caller-owned output for
 * temporary RAM offloading. Unless TA_TINYSCRIPT_OFFLOAD_NO_COLLECT is set,
 * compacts the session first (using the engine's scratch/allocator, with
 * WAITING preserved) so dead objects are omitted and transient eval or
 * SharedArrayBuffer garbage does not cause false refusals.
 * Non-destructive: the session stays open and usable afterward (call
 * ta_tinyscript_session_close to free its RAM).
 *
 * Status codes:
 *   OK          output->length holds the offload image byte count.
 *   LIMIT       distinguished unambiguously via output->length:
 *                 - output->length > output->capacity: output is too small;
 *                   output->length is the exact required byte count (retry
 *                   with a larger output without mutating guest state).
 *                 - output->length == 0: engine scratch/allocator ran out
 *                   during compaction (retry with larger host_scratch or
 *                   TA_TINYSCRIPT_OFFLOAD_NO_COLLECT).
 *   UNSUPPORTED session holds live non-offloadable state (SharedArrayBuffer,
 *               runtime-compiled code, paused RegExp); refused names why.
 *   INVALID     NULL args, overlapping buffers, TRAPped session, fresh
 *               session with unconsumed borrowed input/cli_arguments, or
 *               host-pending state without TA_TINYSCRIPT_OFFLOAD_ALLOW_PENDING. */
ta_tinyscript_status ta_tinyscript_session_offload(
    ta_tinyscript_session *session,
    const ta_tinyscript_offload_request *request,
    ta_tinyscript_buffer *output);

typedef struct {
    const ta_tinyscript_program *program;     /* Borrowed; must match offload program_hash. */
    ta_tinyscript_engine *engine;             /* Borrowed; outlives the session. */
    ta_tinyscript_buffer workspace;           /* Exclusive workspace, or {NULL, cap, 0} for engine allocator. */
    const ta_tinyscript_time_zone *time_zone; /* Borrowed for session's life; NULL: UTC. */
    ta_tinyscript_bytes image;                /* Offload bytes; borrowed for this call only. */
    const uint8_t *scope_key;                 /* Must match offload scope_key (32 bytes or NULL). */
    /* Required slot_count (0: accept whatever slot_count the offload image
     * carries; nonzero: refuse as INVALID if slot_count differs). */
    uint32_t slot_count;
    uint32_t flags;                           /* Reserved (0). */
} ta_tinyscript_reload_request;

/* Verify an offload image and reopen the session on engine for program.
 * Zero internal allocation beyond the session's workspace or engine's
 * allocator. Strictly transactional: on any failure (including LIMIT),
 * *session is NULL, all temporary memory is released, engine->realms and
 * engine->current are untouched, and diagnostic (if non-NULL) names why.
 *
 * Status codes:
 *   OK          *session is ready to call, run, resume, reply, or run_jobs.
 *   STALE       format_version, runtime_abi_hash, program_hash, or scope_key
 *               mismatch — host must cold-start from durable app state.
 *   INVALID     corrupt/truncated image, bad magic or unkeyed checksum,
 *               slot_count mismatch, failed invariant check, or overlapping
 *               buffers.
 *   LIMIT       workspace, allocator cap, or engine->frame_limit too small.
 *   UNSUPPORTED image uses a feature this build/engine cannot reload. */
ta_tinyscript_status ta_tinyscript_session_reload(
    const ta_tinyscript_reload_request *request,
    ta_tinyscript_session **session,
    ta_tinyscript_diagnostic *diagnostic);
```

#### Ownership and lifetime table

| Object / buffer | Owner | Created / supplied | Read / written when | Lifetime ends | Threading |
|---|---|---|---|---|---|
| `output` (`ta_tinyscript_buffer *` in `offload`) | Caller | Before `session_offload` | Written during `session_offload`; must be disjoint from `session`, `engine`, and `refused` | Caller-managed; self-contained ephemeral bytes valid until runtime/program/scope changes | Engine-serialized during call |
| `scope_key` (in `offload`/`reload`) | Caller | Optional 32 B key | Read-only during call | Borrowed **for the call only** | Engine-serialized during call |
| `refused` (`ta_tinyscript_buffer *` in `offload_request`) | Caller | Optional before `session_offload` | Written only on `UNSUPPORTED` during the call | Caller-managed | Engine-serialized during call |
| `image` (`ta_tinyscript_bytes` in `reload_request`) | Caller | Before `session_reload` | Read-only during `session_reload` | Borrowed **for the call only**; caller may free or reuse immediately after `session_reload` returns | Engine-serialized during call |
| `diagnostic->message` (from `reload`) | Static `.rodata` | Set on `reload` failure | Read by caller after failure | Static lifetime (string literal; `name` empty) | Any thread |
| Reloaded `Session` | Caller (on `Engine`) | Returned by `session_reload` | Used via all `ta_tinyscript_*` session calls | Closed by `ta_tinyscript_session_close` before `Engine` and `Program` | One thread at a time (serialized with `Engine`) |
| `time_zone` (in `reload_request`) | Caller | Before `session_reload` | Read on `Date`/`Temporal` operations | Must outlive reloaded `Session` (same as `session_open`) | Read-only |
| Prior `ta_tinyscript_step` views on `Engine` | `Engine` (`host_packet`) | Prior `ta_tinyscript_run` | Invalidated by `session_offload` (swaps in & compacts, matching `ta_tinyscript_collect`) and by `session_reload` | Next call on `Engine` | Engine-serialized |

#### Interaction with session states and existing calls

| Session state | `session_offload` behavior | State of reloaded `Session` |
|---|---|---|
| `DONE` / `THROWN` (between calls, no `pending_requests`) | **OK** (default). Preserves `result_bits`/`result_number`/`result_type` and `has_result` so `read_result`/`read_result_cbor`/`read_settled`/`read_exception` work after reload (`file`/`line`/`column` on `read_exception` become empty/`0`). | Between calls, same status and result. |
| Queued `promise_jobs` (between calls) | **OK** (default). Preserves `promise_jobs` and `promise_head`. | Call `ta_tinyscript_run_jobs` as usual. |
| `SUSPENDED` (generator export paused on `yield`) | **OK** (default). Preserves parked frames and `effect.request`. | Call `ta_tinyscript_resume` with same `request` ID, then `ta_tinyscript_run`. |
| `YIELD` (fuel exhausted mid-call) | **OK** (default) when `hot.pending == 0` (preserves parked frames and `fuel_credit`); **`UNSUPPORTED`** (`"paused regexp"`) in v1 when `hot.pending != 0` (`TA_ERROR_PAUSED` mid-RegExp). | Call `ta_tinyscript_run` to continue, or `ta_tinyscript_cancel` / new `ta_tinyscript_call` to abandon. |
| `EFFECT` / `NOTIFY` / `WAITING`, or non-empty `pending_requests` | **`INVALID`** by default; **OK** with `TA_TINYSCRIPT_OFFLOAD_ALLOW_PENDING` (requires the `ta_executor_collect` `WAITING` preservation fix). `step.message` in `Engine->host_packet` is **not** saved (caller already read or copied it before offloading, as with `ta_tinyscript_collect`, `tinyscript.h:460`). | Parked on same effect/wait; caller supplies `ta_tinyscript_reply` for matching request ID(s), then `ta_tinyscript_run`. |
| `TRAP` (unrecoverable trap or failed module start) | **`INVALID`**. | N/A |
| `fresh == true` (opened, module start never ran) | **`OK`** if `input` and `cli_arguments` are empty; **`INVALID`** if non-empty borrowed `input`/`cli_arguments` have not been consumed yet (run module start first). | Fresh session ready for first call. |
| Interaction with `ta_tinyscript_collect` | `session_offload` compacts internally by default (`NO_COLLECT` opts out for fixed-workspace callers without compaction scratch). | Reloaded session starts compact (tight heap sizing computed for target arch). |

### 5. Two-pillar model: Host Protocol for durable values vs Offload for temporary RAM spill (and the `*cbor*read*` / `read_globals` family)

Auditing every caller of `ta_tinyscript_read_globals`,
`ta_tinyscript_write_globals`, `ta_tinyscript_read_cbor_slot`, and
`ta_tinyscript_write_cbor_slot` on `main` shows a striking fact:

- **Zero generic Tinyscript callers use them:** `tools/main.c`,
  `tools/wasm-runtime/runtime.c`, all standalone examples, and all `core`
  language bindings (`spec/api.xml` already puts all four in
  `tier="c-low-level"`) use **only** Host Protocol v2 +
  `ta_tinyscript_call` + `ta_tinyscript_read_result_cbor`.
- **`read_globals` does not even work for ES modules:** `tinyscript.h:544`
  explicitly documents that ES module bindings, closures, `Map`/`Set`,
  symbols, cycles, promises, and suspended frames are excluded — it only
  scrapes `globalThis` and classic-script declarations (`declare_name`).
- **One real gap in `ta_tinyscript_read_result_cbor`:** currently
  `realm.c:3115` (`tinyscript.h:473`) restricts `read_result_cbor` to
  `status == TA_TINYSCRIPT_DONE`, so an ES-module caller cannot read a
  structured object yielded by `TA_TINYSCRIPT_SUSPENDED` or thrown by
  `TA_TINYSCRIPT_THROWN` without dropping down to `save_result` +
  `read_cbor_slot`. Widening `ta_tinyscript_read_result_cbor` to accept
  `DONE`, `SUSPENDED`, and `THROWN` closes that gap cleanly in a few lines.

This snaps generic Tinyscript into **two clean, orthogonal mechanisms**:

| Mechanism | Purpose | Survives code / runtime upgrades? | Works on ES modules & standalone WASM? |
|---|---|---|---|
| **1. Host Protocol (+ `call` / `read_result_cbor`)** | **All durable state, host I/O, and value exchange** (`request` / `notify` checkpoints, or `export function saveState()` / `loadState(data)`). | **Yes** (application-versioned plain data) | **Yes** (both Bytecode and `--target wasm`) |
| **2. `session_offload` / `session_reload`** | **Temporary RAM spill & suspension beyond available heap** (full live JS heap, closures, `Map`/`Set`, generators, parked frames). | **No — returns `TA_TINYSCRIPT_STALE`** | **Yes** (Bytecode VM) |

#### Exposing freestanding CBOR in the public C API

Forcing value exchange and durable state through the Host Protocol and
`ta_tinyscript_call` / `ta_tinyscript_read_result_cbor` should never force C
embedders to pull in a third-party CBOR library. Tinyscript already contains
a freestanding CBOR codec (`src/wire.h` / `src/wire.c`), and this repository
already establishes a clean, zero-allocation, ≤3-parameter public CBOR design
(`tinyactors-core/include/tinyactors/cbor.h`).

Expose a public freestanding **`ta_tinyscript_cbor_*`** surface (in
`include/tinyscript.h` or a companion `include/tinyscript-cbor.h`) covering:
- Streaming CBOR writer (`ta_tinyscript_cbor_writer` over caller-owned
  `ta_tinyscript_buffer`, returning `TA_TINYSCRIPT_LIMIT` with exact required
  length when short) for encoding `call` arguments and host-protocol replies.
- Streaming cursor / flat token decoder (`ta_tinyscript_cbor_document` over
  caller-owned tokens, returning views into the CBOR bytes) for reading
  `ta_tinyscript_read_result_cbor` outputs and host-protocol requests.
- Host-protocol v2 frame helpers (parsing `[kind, id, method, args]` and
  writing `[2, id, value]` / `[3, id, error]` replies).

#### The durability contract & disposition of `read_globals` / `read_cbor_slot`

- **Durability = start a new session with extracted serializable state:**
  Whenever a session must survive a `Program` deploy or `libtinyscript`
  upgrade (or when `ta_tinyscript_session_reload` returns
  `TA_TINYSCRIPT_STALE`), the host starts a fresh session and passes the
  previously extracted serializable state to an entrypoint function (just as
  any normal process initializes from durable storage). Guest code owns that
  schema explicitly.
- **Stop positioning `read_globals` as Tinyscript's general offloading or
  value-extraction API** (and update docs/website exhibits once
  `session_offload` lands).
- **Keep `read_globals` / `write_globals` / `read_cbor_slot` /
  `write_cbor_slot` quietly in `c-low-level`** for specialized classic-script
  / fixed-slot C embedders, outside all managed bindings and general docs.

## Pros and Cons

**Pros:**
- Unlocks true temporary RAM offloading for real ES-module TypeScript/JS
  sessions (closures, XState machines, agent loops, `Map`/`Set`, suspended
  generators, parked frames) at **~140 B – 5 KiB** per session (~140×–9,800×
  smaller than `quickjs-wasi`).
- Structurally enforces non-durability (`offload`/`reload` naming,
  `TA_TINYSCRIPT_STALE`, optional 256-bit `scope_key` with HMAC-SHA-256,
  and random per-process default `scopeKey` in hosted bindings).
- Clean two-pillar story for generic Tinyscript: Host Protocol + public
  freestanding CBOR for all durable state and value exchange;
  `session_offload` for temporary RAM spill.
- Portable across `x86_64`, `arm64`, and `wasm32`, deterministic, zero
  per-event or per-idle-session cost, and fits ADR 0024 with no new runtime
  noun.

**Cons:**
- Non-trivial C surface to build (~800–1,100 LOC for trusted/HMAC offload
  across 17 `ta_object_kind`s, ~25 brands, and 5 frame domains, plus the
  public CBOR wrapper).
- Cannot survive `libtinyscript` upgrades or `Program` recompiles (by
  fundamental design; callers must always have a cold-start / entrypoint
  recovery path on `TA_TINYSCRIPT_STALE`).
- v1 refuses sessions holding live `eval` / `new Function` / `ShadowRealm`
  closures (and `TA_ERROR_PAUSED` mid-RegExp pauses) until v2 lands.
- Reload is slower than raw `memcpy` because `ta_ordered_table` hash buckets
  and `ta_key.tail.data` pointers are rebuilt and runtime RegExps are
  recompiled (still single-digit microseconds for KiB-sized sessions).

## Decisions settled (2026-12-09)

1. **Durability & anti-database guardrails:** Heap offloading is strictly
   ephemeral RAM evacuation (`ta_tinyscript_session_offload` /
   `ta_tinyscript_session_reload`), never durability (do not embed Program
   ROM). Use `TA_TINYSCRIPT_STALE`, optional 32-byte `scope_key`
   (HMAC-SHA-256) in C11, and a random per-process default `scopeKey` in
   hosted bindings. Document clearly that durability means extracting a
   serializable value from the old session and passing it into a new
   session's entrypoint function.
2. **Trust & validation level (Option A — trusted swap data with footgun
   protection):** Verify the 32-byte HMAC-SHA-256 / SHA-256 trailer,
   complete `runtime_abi_hash` (including the `ta_build_image` intrinsic
   handle digest), `program_hash`, host-config guards (`slot_count`,
   `engine->frame_limit`, buffer overlap), transactional
   `TA_TINYSCRIPT_LIMIT` rollback, cross-arch sizing / little-endian BigInt
   / canonical NaN / `TA_WELL_KNOWN_REGEXP_CACHE` clearing, and debug/CI
   invariant assertions (~800–1,100 LOC). Do not build the ~600-LOC
   untrusted-adversary per-brand validator.
3. **v1 suspension & linked-code scope:** Support idle sessions, queued
   `promise_jobs`, `SUSPENDED` generator exports, and `YIELD` (excluding
   paused RegExp) by default, with `EFFECT` / `NOTIFY` / `WAITING` /
   `pending_requests` behind `TA_TINYSCRIPT_OFFLOAD_ALLOW_PENDING` (plus the
   1-line `ta_executor_collect` `WAITING` fix). Refuse live `eval` / `new
   Function` / `ShadowRealm` linked refs in v1 (`UNSUPPORTED`,
   `"runtime-compiled code"`), with linked-module bundling deferred to v2.
4. **Value exchange & public CBOR API:** Expose Tinyscript's freestanding
   CBOR reader/writer and host-protocol frame helpers in the public C API
   (`ta_tinyscript_cbor_*`) so callers never need a third-party CBOR library.
   Widen `ta_tinyscript_read_result_cbor` to accept `DONE`, `SUSPENDED`, and
   `THROWN`. Place `session_offload` / `session_reload` in `spec/api.xml`'s
   `core` tier, and leave `read_globals` / `write_globals` /
   `read_cbor_slot` / `write_cbor_slot` quietly in `c-low-level`.
