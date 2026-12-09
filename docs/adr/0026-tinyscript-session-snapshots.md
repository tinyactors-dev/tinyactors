# ADR 0026: Tinyscript compact session heap snapshots

**Status:** Proposed
**Date:** 2026-12-09

## Verdict up front

The premise that a Tinyscript session heap is "95% pointer-free raw bytes"
is **false**. Auditing every struct in `tinyscript/src/` shows that a live
session heap is densely populated with native-width C pointers
(`sizeof(void *)`, 8 bytes on `x86_64`/`arm64` vs 4 bytes on `wasm32`),
ASLR-dependent pointers into `Program` and `.rodata`, and ABI padding. A raw
`memcpy` dump cannot survive across processes, restarts, or architectures.

The underlying goal, however, **holds up cleanly**: compact, portable,
self-validating session heap snapshots are genuinely feasible and **140× to
9,800× smaller** than `quickjs-wasi`'s `1.31 MiB` raw (`107 KiB` gzipped)
snapshot — measured on this codebase at **~140 B** for an idle counter,
**~4.7 KiB** (`1.7 KiB` gzipped raw) for a 2.4 KiB checkout order with a
closure and `Map`, and **~400–1,100 B** (`263–956 B` gzipped raw) for a
mid-call parked generator or host effect. Two architectural choices Tinyscript
already made enable this:

1. Immutable built-in intrinsics live in the shared `Program` image heap
   (`TA_IMAGE_BASE + k`, `src/image.c`), never inside per-session heaps.
2. The compacting collector (`ta_heap_copy_out` / `ta_relocate_object`,
   `src/heap.c:692-934`) already walks and relocates every intra-heap pointer
   across all 17 `ta_object_kind`s.

Making heap snapshots canonical for **same-version RAM offloading and live
session checkpointing** works cleanly only if we use a **canonical
pointer-free binary wire format** (not a raw heap dump), validate every
internal invariant in O(N) on restore (never trusting serialized runtime RegExp
bytecode or unchecked internal arrays), and explicitly handle eight concrete
traps uncovered in the codebase (`TA_LINKED_FLAG` raw pointers in `eval`
closures, `TA_OBJECT_SHARED` host blocks, `TA_WELL_KNOWN_REGEXP_CACHE`
engine-epoch coupling and raw RegExp VM bytecode, `ta_ordered_table.ordinals`
iterator cursors, `ta_executor_collect` silently abandoning `WAITING`
sessions, `pending_requests` host-ID coupling, `ta_bridge_function` raw
`state->module` pointers, and `fresh` session borrowed input).

`ta_tinyscript_read_globals` / `ta_tinyscript_write_globals` (and
`read_cbor_slot` / `write_cbor_slot`) stay as a **distinct, complementary
layer**: portable, schema-level CBOR value extraction, host inspection, and
cross-version SCXML migration (`v1 -> v2`), which a program-bound heap
snapshot cannot replace.

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First: the application developer and capacity planner** running
  Workers-style hosts, durable AI agent loops (Pi), XState machines, or
  long-lived per-tenant JS sessions where millions of sessions sit idle or
  parked between events. Today, sessions holding closures, class instances,
  `Map`/`Set`, `Date`, `RegExp`, `TypedArray`, cyclic graphs, ES module
  bindings, or suspended generators cannot be offloaded via `read_globals`
  (which refuses functions, symbols, cycles, and promises, and omits module
  bindings and suspended frames).
- **Then: the operator**, who needs predictable, small blobs (~0.14–5 KiB)
  in SQLite, Redis, or object storage with O(1) program-mismatch rejection
  and deterministic failure modes when a session uses non-snapshotable host
  resources (`SharedArrayBuffer`, `eval`).
- **Then: the C embedder and binding author** (Node-API, Swift, Kotlin,
  WebAssembly from [ADR 0024](0024-tinyscript-api-and-binding-architecture.md)),
  who get one freestanding C11 snapshot/restore mechanism instead of forcing
  application code to hand-serialize JS object graphs into JSON or CBOR.
- **What already answers parts of this:**
  - `ta_tinyscript_read_globals` / `ta_tinyscript_write_globals` and
    `ta_tinyscript_read_cbor_slot` / `ta_tinyscript_write_cbor_slot`
    (`tinyscript/include/tinyscript.h:527-552`) already handle portable value
    exchange, host inspection, and cross-version SCXML migration
    (`tinyscript/datamodel/datamodel.c:1452-1790`).
  - `ta_heap_copy_out` and `ta_relocate_object` (`tinyscript/src/heap.c:692-934`)
    already enumerate every live object and intra-heap pointer.
  - `ta_park` (`tinyscript/src/realm.c:310-365`) already separates resting
    session state (`ta_session_kept`) from active call-stack state
    (`ta_frame`s + `hot.values`).
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event, per idle session | **zero bytes and zero instructions** (no new fields on `ta_tinyscript_session`, `ta_object`, or `ta_record`; only one 32-byte content hash computed once in `ta_tinyscript_program_open`) |
  | `ta_tinyscript_program_open` | one linear hash pass over the `.wasm` image bytes (~10–50 µs for typical 50–300 KiB images) + 32 bytes stored on `ta_tinyscript_program` |
  | snapshot / restore CPU | O(live objects + live bytes + parked frames); restore also performs O(N) structural validation, rebuilds `ta_ordered_table` hash buckets, and recompiles any runtime-constructed `RegExp`s from `(source, flags)` |
  | library code size & maintenance | ~1,400–2,000 lines of freestanding C11 (~30–45 KiB compiled), zero external dependencies, tree-shaken out by linkers when unused; ongoing invariant-table sync when new `ta_object_kind`s or record brands are added (guarded by `_Static_assert`, exhaustive switches with `-Werror`, and ASan/UBSan fuzzing) |
  | C11 API surface | +2 functions (`ta_tinyscript_session_snapshot`, `ta_tinyscript_session_restore`), +2 request structs, +1 flags enum; every function respects the ≤3-parameter rule |
  | per language binding | ~60–100 lines of FFI shim if placed in `spec/api.xml`'s `core` tier (`session.snapshot()` -> bytes, `engine.restoreSession(program, bytes, ...)` -> `Session`) |

- **Out of scope:**
  - **Cross-version migration** (restoring a `Program v1` session onto
    `Program v2`): stays with `read_globals` / `read_cbor_slot` and
    `tinyscript/datamodel`'s `ta_adapter_migrate`.
  - **Persisting `SharedArrayBuffer` memory:** shared blocks are host-owned
    and shared across threads (`d-shared-memory`); sessions holding live
    shared blocks refuse snapshots.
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
| 5 | **`ta_executor_collect` silently abandons `TA_TINYSCRIPT_WAITING` sessions** | `realm.c:1271-1279, 2855-2861` | `ta_executor_collect` explicitly guards `YIELD`, `EFFECT`, `NOTIFY`, and `SUSPENDED`, then falls through to `ta_between_calls` for `TA_TINYSCRIPT_WAITING`, which calls **`ta_abandon`** and wipes the waiting top-level-await frames! Calling `ta_executor_collect` directly inside `session_snapshot` would silently destroy a `WAITING` session. | Prerequisite fix in `realm.c:2856`: add `state->hot.status != TA_TINYSCRIPT_WAITING` to `ta_executor_collect`'s preserved-call check so collecting (and snapshotting with `ALLOW_PENDING`) never abandons a waiting module start. |
| 6 | **Active call frames & host-coupled `pending_requests`** | `runtime.h:302-318, 368-435`; `realm.c:310-365, 2969, 3000` | When not `ta_at_rest`, a session carries parked `ta_frame`s (raw `function`, `locals`, `segment_end`), `hot.values`, `fuel_credit`, `call_overflow`, `guest_realm`, `promise_jobs`/`promise_head`/`promise_draining`, `effect.request`, `hot.pending_error`, and effect continuation fields (`pending_intrinsic`, `effect_truth_result`, `effect_result`, `effect_date_result`, `effect_intl_result`, `effect_atomics`, `resume_kind`). Note `TA_SESSION_REST_BYTES` also includes `external_call` (`runtime.h:435`) and `TA_SESSION_HOT_BYTES` includes `error_message` (`builtin.h:614`), neither of which is serialized. Meanwhile, `pending_requests` (`fetch`, `setTimeout`, `requestAsync`, `Atomics.waitAsync`) and an active `EFFECT` hold **host-side request IDs** whose external timers/sockets do not exist in another process unless reconciled by the host. | Separate **self-contained states** (idle, queued `promise_jobs`, `SUSPENDED` generator exports, `YIELD`) from **host-coupled states** (`EFFECT`, `NOTIFY`, `WAITING`, or non-empty `pending_requests`). Refuse host-coupled states by default (`TA_TINYSCRIPT_INVALID`) unless the caller opts in via `TA_TINYSCRIPT_SNAPSHOT_ALLOW_PENDING`. |
| 7 | **Host-borrowed session inputs & engine-owned `thrown` location** | `runtime.h:383-384, 391, 469-478, 660`; `tinyscript.h:368-373, 476-486` | `session->time_zone` is host-borrowed (`d-date-policy`, not session state). If `fresh == true`, `input` and `cli_arguments` are borrowed from the initial `session_request` and not yet consumed by module start. `Engine->thrown` (file/line/column of last exception) lives on `Engine`, not `Session`. | `restore` takes a fresh `const ta_tinyscript_time_zone *` (same as `session_open`). Snapshotting a `fresh` session whose `input`/`cli_arguments` are non-empty refuses (`INVALID`); `read_exception` after restoring a `THROWN` session still reads `name`/`message` from the heap, with `file = ""` and `line = column = 0` (already documented in `tinyscript.h:480`). |
| 8 | **Writable linear memory (`memory_writable`)** | `runtime.h:178`; `realm.c:93, 1000`; `wasm.c:762` | Normal Tinyscript JS/TS bytecode programs have `memory_writable == false` (0 bytes of linear memory). Only raw WebAssembly modules emitting memory stores set `memory_writable == true`, adding `pages * 65,536 B` at the top of the heap (and raw-WASM exports may produce `result_type == TA_I64`, `realm.c:2285-2290`). | Serialize linear memory pages only when `program->memory_writable` is true (zero cost for all JS/TS sessions), and permit `result_type == TA_I64` only when `!program->explicit_abi`. |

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

### 1. Wire format: canonical pointer-free binary, never a raw heap dump

Choose a **canonical, little-endian, pointer-free binary format** over a
same-architecture raw heap dump:

| Property | Canonical pointer-free binary (chosen) | Raw heap dump + pointer fixup table |
|---|---|---|
| Cross-architecture (`x86_64` ↔ `arm64` ↔ `wasm32`) | **Yes** (same wire bytes everywhere) | **No** (pointer width, alignment, padding differ) |
| Snapshot size | **~2×–3.9× smaller** (no pointers, padding, hash buckets, free slots, or executor caches) | Larger; carries dead hash buckets and 8 B pointers |
| Untrusted/corrupt blob validation | **O(N) structural construction** (buckets, pointers, shapes, RegExp bytecode rebuilt from validated inputs) | Fragile; raw structs hide padding, union mismatches, and forged internal pointers |
| Determinism | **Bit-for-bit deterministic** (no ASLR addresses or uninitialized padding) | Leaks host ASLR addresses unless scrubbed |
| Implementation effort | ~1,400–2,000 LOC (one encoder + one validating decoder reusing `heap.c`'s object switch) | ~700–1,000 LOC, plus a separate full validator anyway |

#### Snapshot layout

```text
Header (fixed, little-endian):
  magic[4]             = "TSSP"
  format_version       = uint16 (1)
  flags                = uint16 (HAS_PARKED_FRAMES | HAS_PENDING_REQUESTS | HAS_LINEAR_MEMORY)
  runtime_abi_hash[8]  = uint64 (build-time hash of builtins-bc, native/driver/brand enums, wire semantics)
  program_hash[32]     = SHA-256 of the compiled .wasm image bytes
  slot_count           = uint32
  mutable_global_count = uint32
  session_wk_count     = uint32
  object_count         = uint32 (highest live handle id; handles keep stable ids)
  live_object_count    = uint32
  payload_hint_bytes   = uint32 (upper bound for one-shot restore arena sizing)

Session scalar state:
  status, result_type, pending_error
  semantic_flags (started | fresh | host_globals | has_result |
    has_read_only_fields | has_guest_accessors | builtins_patched |
    has_proxies | has_prototype_proxies | has_read_only_index)
  result_bits, result_number, next_request, effect_request,
    initializing, read_only_mask, program_array_prototype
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
  free_head on restore). Each handle encodes:
    kind, nonextensible, kept_next, and kind-specific canonical payload:
    - STRING: length + UTF-16LE bytes
    - BIGINT: sign + limb count + limbs[]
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
      validated uint8 + uint32 rather than raw double in locals[0].
    - For ta_bridge_function frames: locals[0] encoded as 1-bit module_domain
      (program | builtins).
    - Constants in locals[fn->const_base .. fn->frame_width - 1] are NEVER
      stored; restore reloads them directly from fn->constants.

Linear memory section (present iff HAS_LINEAR_MEMORY):
  pages + pages * 65536 raw bytes (only for raw-WASM memory_writable programs).
```

#### Versioning and program fingerprinting

- **`program_hash` (32-byte SHA-256 over the `.wasm` image):** computed once
  during `ta_tinyscript_program_open` and stored on `ta_tinyscript_program`.
  `restore` rejects any snapshot whose `program_hash` differs with
  `TA_TINYSCRIPT_INVALID` and diagnostic `"program mismatch"`. This guards
  every function index, bytecode PC, literal offset, `literal_layouts`
  index, `mutable_globals` count, and image handle table in one constant-time
  check.
- **`runtime_abi_hash` (64-bit build-time hash):** hashes `builtins-bc.inc`
  bytes, `ta_object_kind`, `ta_brand`, `ta_driver_kind`, and `TA_NATIVE_*`
  ordinals. Any runtime rebuild that changes precompiled built-in bytecode
  or native IDs invalidates old snapshots cleanly instead of misinterpreting
  a `TA_BUILTINS_FLAG` closure or driver step.
- **`format_version`:** bumped on any wire-format change.

### 2. Runtime-compiled code (`eval` / `new Function` / `ShadowRealm`)

| Option | Behavior | Trade-off |
|---|---|---|
| **v1: Refuse live linked code cleanly (recommended for v1)** | After compaction, if any live closure (`TA_LINKED_FLAG`), generator frame (`linked < 0`), bridge frame, `ta_key` / `TA_STRING` (`>= TA_LINKED_BASE && < TA_BUILTINS_LITERAL_BASE`), or shaped record (linked `literal_layouts`) references a `ta_linked_instance`, `snapshot` returns `TA_TINYSCRIPT_UNSUPPORTED` with reason `"runtime-compiled code"`. Sessions that called `eval` transiently and dropped the resulting functions **succeed** after compaction. | Keeps v1 simple, zero coupling to `Engine->compile_cache`, zero compiler dependency in runtime-only hosts (`libtinyscript-runtime.a`). Blocks offloading sessions that retain live `new Function` closures (e.g. Zod v4 JIT validators if held across idle turns). |
| **v2: Bundle linked modules + remap `literal_base`** | Append a `LinkedModules` section holding each reachable `ta_linked_instance`'s compiled bytecode image (or source text) and its original `literal_base`. On restore, load each linked module into the target `Engine`'s compile cache (requires `compile_cache_bytes > 0`), allocate a fresh `new_base`, and rewrite every `TA_LINKED_FLAG` closure's raw instance pointer, every linked `TA_STRING` / `ta_key` literal offset (`offset - old_base + new_base`), and every linked `literal_layouts` pointer. | Fully restores Zod v4 JIT closures and live `ShadowRealm`s while keeping `d-transparent-compiler` intact. Adds ~500–800 LOC, requires an allocator + compile cache on the restoring `Engine`, and increases snapshot size by the compiled linked bytecode. |

Recommendation: ship **v1 refuse** first so the core snapshot/restore
mechanism, validator, and bindings land cleanly, and route **v2 linked-code
bundling** as a dedicated follow-on packet (important before claiming full
Pi / Zod v4 offloading parity under `d-real-code` and
`d-transparent-compiler`).

### 3. Security and untrusted/corrupted snapshot validation

Because `tinyscript` runs inside freestanding C11 hosts and untrusted-code
sandboxes, **a corrupted or hostile snapshot blob must never cause
out-of-bounds memory reads, writes, C undefined behavior, or zero-fuel
infinite loops**.

Our adversarial audit found unchecked assumptions across ten C modules
(`builtin.h`, `realm.c`, `image.c`, `object.c`, `property.c`, `interpreter.c`,
`driver.c`, `native.c`, `builtin-regexp.c` / `regexp-vm.c`,
`builtin-typedarray.c`, `builtin-iterator.c`, `builtin-fetch.c` / `fetch.c`,
`builtin-intl.c`, `builtin-temporal-zone.c`). To make `ta_tinyscript_session_restore`
genuinely memory-safe against arbitrary bytes, the decoder must enforce
**every** invariant below in O(N) before returning the `Session` (and CI must
fuzz `restore` + `run` under ASan/UBSan):

1. **Header, sizing & arithmetic bounds:** exact `magic`, `format_version`,
   `runtime_abi_hash`, `program_hash`; `mutable_global_count == program->mutable_globals`;
   `session_wk_count == program->image.session_well_known_count`;
   `object_count < TA_IMAGE_BASE`; checked overflow-free sizing for
   `slot_count` (`record_bytes` math on 32-bit `wasm32`, `realm.c:999`) and
   request `slot_count` matching when specified; valid `status` and
   `result_type` (`TA_I64` only when `!program->explicit_abi`); strict cursor
   bounds checks with zero trailing bytes.
2. **Handle table, intrusive lists & cycle checks:**
   - Every live handle in `1..object_count` has a valid `ta_object_kind`
     (never `TA_OBJECT_SHARED`); `free_head` is constructed solely by the
     decoder from omitted slots (acyclic by construction).
   - `kept_head` / `kept_next` verified acyclic and in `1..object_count`.
   - `layout_head` / `list_next` reconstructed solely from validated
     `TA_OBJECT_LAYOUT` handles; each layout's `parent` is `0` or a
     `TA_OBJECT_LAYOUT` handle with strictly smaller `count` (acyclic by
     construction).
   - **Zero-fuel DoS prevention:** O(N) 3-color cycle check over all
     `prototype` edges (`TA_OBJECT_RECORD`, `TA_OBJECT_ARRAY` — `property.c:60-68`)
     and all `TA_OBJECT_BOUND_FUNCTION.target` edges (`native.c:63`,
     `builtin-function.c:239, 888`), plus `bound.properties` is `0` or
     `TA_OBJECT_RECORD`.
3. **Unchecked-slot roots (`ta_handle_slot` invariants):**
   - `overrides`: `0` or `!dense && mapped` `TA_OBJECT_TABLE` (`image.c:92-94`)
     whose every key is a valid image handle `TA_IMAGE_BASE + 1 .. TA_IMAGE_BASE + image.count`
     and every value is a valid session handle of matching `kind` (`RECORD`
     or `ARRAY`, `image.c:35, 52`) with `record->identity == image_id`.
   - `pending_requests` (`realm.c:2969`, `timers.c:88`, `atomics-host.c:85`,
     `interpreter.c:588`) and `nonextensible_natives` (`object.c:878`): `0`
     or `!dense && mapped` `TA_OBJECT_TABLE`.
   - `promise_jobs`: `0` or dense `TA_OBJECT_ARRAY` with `promise_head <= used`.
   - `call_overflow`: `0` or dense `TA_OBJECT_ARRAY`.
   - `root_handle`: `0` or a `TA_OBJECT_RECORD` handle.
   - `well_known[]`: each nonzero ID is a valid session or image handle of
     its expected well-known kind; `TA_WELL_KNOWN_REGEXP_CACHE` is always
     restored as `0`.
4. **Object payload & per-brand structural invariants:**
   - `TA_OBJECT_STRING`: even UTF-16LE byte length.
   - `TA_OBJECT_RECORD`: exact canonical lookup table mapping every
     `(brand, indices)` to its **required `boxed` flag and C struct size**
     (preventing `ta_record_size` priority confusion at `builtin.h:537-551`
     where `indices > boxed > brand`); `field_count <= TA_RECORD_SHAPED`;
     when `TA_RECORD_TABLE`, table is `!dense && mapped`; when
     `TA_RECORD_SHAPED`, `compact.shape` resolves to a valid session
     `TA_OBJECT_LAYOUT`, image layout, or `program->literal_layouts[idx < program->layout_count]`,
     value count equals `shape->count`, and `compact.overflow` is allocated
     with `ta_overflow_capacity(shape->count)` slots (next power of 2,
     min 2 — `property.c:1248`, `object.c:338-340`).
   - **TypedArrays, ArrayBuffers & DataViews (`builtin.h:286-290, 387-425`,
     `interpreter.c:4525-4538, 5001-5006`, `builtin-typedarray.c:229, 279, 317`):**
     for `TA_INDICES_BYTES` / `TA_INDICES_BIGINT`, validate
     `box->type < TA_ELEMENT_COUNT` (12), `indices == TA_INDICES_BIGINT` iff
     `type` is `BIGINT64`/`BIGUINT64`, `offset % elem_size == 0`,
     `byte_length % elem_size == 0`, `store == 0 => offset == 0 && byte_length == 0`,
     `store != 0 => TA_OBJECT_STRING` with `offset <= store->length && byte_length <= store->length - offset`,
     and `buffer == 0` or `TA_BRAND_ARRAYBUFFER`; for `TA_BRAND_ARRAYBUFFER`,
     `shared == false` and `store == 0 || TA_OBJECT_STRING`; for
     `TA_BRAND_DATAVIEW`, `buffer` is `TA_BRAND_ARRAYBUFFER` with
     `offset + length <= buffer->length`.
   - **Branded internal arrays (`fetch.c:28-40`, `builtin-fetch.c:354-367`,
     `builtin-intl.c:31-41`, `builtin-temporal-zone.c:54-65`):** validate
     that internal slot arrays referenced by `TA_BRAND_REQUEST` (dense,
     `size >= 14`), `TA_BRAND_RESPONSE` (dense, `size >= 8`),
     `TA_BRAND_PAIRS_ITERATOR` (dense, `size >= 3`), `TA_BRAND_INTL` (dense,
     per-kind exact slot width), `TA_BRAND_ITERATOR_HELPER`, and `Temporal`
     zone tables are dense `TA_OBJECT_ARRAY`s meeting their exact minimum
     size.
   - **Runtime `RegExp`s (`builtin-regexp.c`, `regexp-vm.c`):** never load
     serialized RegExp VM bytecode; recompile from validated `(source, flags)`
     on restore. Refuse `hot.pending != 0` (`TA_ERROR_PAUSED`) in v1.
   - **`TA_OBJECT_TABLE` / `TA_OBJECT_ARRAY`:** rebuild every key via
     `ta_make_key`; freshly allocate and populate `buckets`; when
     `has_ordinals`, validate `ordinals[0..used-1]` strictly ascending and
     `<= last_ordinal`.
   - **`TA_OBJECT_ITERATOR` (`builtin-iterator.c:152-180`):** when `!done && !array_like`,
     validate `source` enum, verify `receiver` matches the required live
     handle kind (`TA_OBJECT_ARRAY`, `TA_OBJECT_STRING`, or `!dense`
     `TA_OBJECT_TABLE` with allocated `ordinals`).
   - **`TA_BRAND_GENERATOR` (`interpreter.c:505-546`):** validate `state < 4`,
     `frame != NULL` iff `SUSPENDED_START` or `SUSPENDED_YIELD`,
     `fn->bc != NULL`, `local_count <= fn->const_base <= fn->frame_width`,
     `local_count + value_count <= capacity`, `value_count <= TA_VALUE_DEPTH`,
     and valid non-`TA_BC_FAR_TARGET` `position < fn->bc_count`.
   - **`TA_OBJECT_CLOSURE` / `TA_OBJECT_NAMESPACE`:** `fn_index` in bounds,
     `capacity` matches capture count, cell IDs are valid `TA_OBJECT_CELL`
     handles (except last cell `guest_realm` on `TA_BUILTINS_FLAG` closures);
     `namespace_index < program->namespace_count`.
5. **Parked `ta_frame` invariants (`interpreter.c:802-812, 3201-3208, 3951-3956, 5893-5895`, `driver.c:151-155`, `native.c:1241-1263`, `linked.c:186-219`):**
   - Every non-driver, non-bridge frame has `fn->bc != NULL`,
     `position < fn->bc_count`, and **`bc[position].opcode != TA_BC_FAR_TARGET`**
     (preventing `__builtin_unreachable()` at `interpreter.c:5895`).
   - On every non-top frame or whenever `value_count > frame->value_base`,
     require `position > 0 && bc[position - 1].opcode != TA_BC_FAR_TARGET`
     and `bc[position - 1]` is a call/suspendable op with `dst < fn->frame_width`
     (preventing OOB read of `module->functions[op->aux]` and OOB write to
     `locals[op->dst]` at `interpreter.c:3955-3956`).
   - Validate `frame->return_mode` enum bounds, and require
     `frame->value_base >= 1` for `TA_RETURN_SAVED` / setter-trap modes
     (preventing `hot->value_count` underflow at `interpreter.c:802-812`).
   - `value_base <= value_count` and monotonic across the frame stack;
     `frame_count <= engine->frame_limit` (if nonzero); `live_local_count == fn->const_base`,
     with `locals[fn->const_base .. fn->frame_width - 1]` always reloaded
     from `fn->constants`.
   - `ta_driver_function` frames: `position` in `{2, 3, 4}` (`RETURNED`,
     `THREW`, `CONTINUE`); validated integer `(kind < TA_DRIVER_KINDS, step)`
     packed cleanly into `locals[0]` (never raw `NaN`/out-of-range `double`,
     `driver.c:152-153`); for `TA_DRIVER_REPLAY`, validate `window` is a
     dense `TA_OBJECT_ARRAY` with `2u + count <= window->elements.size`
     (`native.c:1249-1262`).
   - `ta_bridge_function` frames: `position` in `{2, 3}` (`RETURNED`,
     `THREW`); `locals[0]` reconstructed from 1-bit `(program | builtins)`.

**Security boundary (explicit):**
- **C memory safety:** **self-validating** — enforcing the rules above (plus
  ASan/UBSan fuzzing in CI) guarantees that even arbitrarily mutated blobs
  fail cleanly with `TA_TINYSCRIPT_INVALID` and zero OOB/UB or zero-fuel
  hangs in freestanding C11.
- **Guest semantic integrity:** **host responsibility** — a structurally
  valid tampered blob could still alter JS numbers/strings or move a parked
  frame's PC to another valid instruction in the same function. Hosts
  storing snapshots on untrusted media (client devices, unauthenticated
  caches) must wrap the blob in an AEAD/HMAC tag keyed by the host.

### 4. Proposed C11 API, concepts, and lifetimes

Following [ADR 0024](0024-tinyscript-api-and-binding-architecture.md) and
the ≤3-parameter rule (`tinyscript/tools/lint/rules/at-most-three-parameters.yml`),
snapshots introduce **no new runtime noun** — they are two operations on
the existing `Program` / `Engine` / `Session` model:

```c
typedef enum {
    /* Default (0): compact first, allow idle sessions (DONE, THROWN, or
     * initialized with no active call), queued promise_jobs, SUSPENDED
     * generator exports, and YIELD fuel pauses (except paused RegExp);
     * refuse host-pending states (pending_requests non-empty, EFFECT,
     * NOTIFY, WAITING). */
    TA_TINYSCRIPT_SNAPSHOT_DEFAULT = 0,
    /* Opt in to snapshotting sessions with active EFFECT / NOTIFY / WAITING
     * or non-empty pending_requests. The host must persist and reconcile
     * its own pending request IDs across restore. */
    TA_TINYSCRIPT_SNAPSHOT_ALLOW_PENDING = 1u << 0,
    /* Skip the pre-snapshot compaction pass (useful for fixed-workspace
     * hosts whose engine scratch cannot hold a compaction plan; dead
     * objects remain in the snapshot). */
    TA_TINYSCRIPT_SNAPSHOT_NO_COLLECT = 1u << 1,
} ta_tinyscript_snapshot_flags;

typedef struct {
    uint32_t flags; /* Bitmask of ta_tinyscript_snapshot_flags. */
    /* Optional UTF-8 diagnostic buffer filled on TA_TINYSCRIPT_UNSUPPORTED
     * (e.g. "shared memory", "runtime-compiled code", "paused regexp"),
     * as read_globals' refused buffer. NULL if not wanted. */
    ta_tinyscript_buffer *refused;
} ta_tinyscript_snapshot_request;

/* Serialize a session's complete live state into caller-owned output.
 * Unless TA_TINYSCRIPT_SNAPSHOT_NO_COLLECT is set, compacts the session
 * first (using the engine's scratch/allocator, as ta_tinyscript_collect
 * does, with WAITING preserved) so dead objects are omitted and transient
 * eval/SharedArrayBuffer garbage does not cause false refusals.
 * Non-destructive: the session stays open and usable afterward.
 *
 * Status codes:
 *   OK          output->length holds the snapshot byte count.
 *   LIMIT       distinguished unambiguously via output->length:
 *                 - output->length > output->capacity: output is too small;
 *                   output->length is the exact required byte count (retry
 *                   with a larger output without mutating guest state).
 *                 - output->length == 0: engine scratch/allocator ran out
 *                   during compaction (retry with larger host_scratch or
 *                   TA_TINYSCRIPT_SNAPSHOT_NO_COLLECT).
 *   UNSUPPORTED session holds live non-snapshotable state (SharedArrayBuffer,
 *               runtime-compiled code, paused RegExp); refused names why.
 *   INVALID     NULL args, overlapping buffers, TRAPped session, fresh
 *               session with unconsumed borrowed input/cli_arguments, or
 *               host-pending state without TA_TINYSCRIPT_SNAPSHOT_ALLOW_PENDING. */
ta_tinyscript_status ta_tinyscript_session_snapshot(
    ta_tinyscript_session *session,
    const ta_tinyscript_snapshot_request *request,
    ta_tinyscript_buffer *output);

typedef struct {
    const ta_tinyscript_program *program; /* Borrowed; must match snapshot program_hash. */
    ta_tinyscript_engine *engine;         /* Borrowed; outlives the session. */
    ta_tinyscript_buffer workspace;       /* Exclusive workspace, or {NULL, cap, 0} for engine allocator. */
    const ta_tinyscript_time_zone *time_zone; /* Borrowed for session's life; NULL: UTC. */
    ta_tinyscript_bytes snapshot;         /* Borrowed for this call only. */
    /* Minimum required slot_count (0: accept whatever slot_count the
     * snapshot carries; nonzero: refuse as INVALID if snapshot.slot_count
     * differs, protecting hosts like SCXML that depend on fixed slot counts). */
    uint32_t slot_count;
    uint32_t flags;                       /* Reserved (0). */
} ta_tinyscript_restore_request;

/* Validate snapshot and open a restored session on engine for program.
 * Zero internal allocation beyond the session's workspace or engine's
 * allocator. On failure, *session is NULL, all temporary memory is released,
 * and diagnostic (if non-NULL) names the failure reason.
 *
 * Status codes:
 *   OK          *session is ready to call, run, resume, reply, or run_jobs.
 *   INVALID     corrupt/truncated snapshot, bad magic/version/ABI/program_hash,
 *               slot_count mismatch, failed invariant check, or overlapping buffers.
 *   LIMIT       workspace or allocator cap too small for restored heap/frames.
 *   UNSUPPORTED snapshot uses a feature this build/engine cannot restore. */
ta_tinyscript_status ta_tinyscript_session_restore(
    const ta_tinyscript_restore_request *request,
    ta_tinyscript_session **session,
    ta_tinyscript_diagnostic *diagnostic);
```

#### Ownership and lifetime table

| Object / buffer | Owner | Created / supplied | Read / written when | Lifetime ends | Threading |
|---|---|---|---|---|---|
| `output` (`ta_tinyscript_buffer *` in `snapshot`) | Caller | Before `session_snapshot` | Written during `session_snapshot`; must be disjoint from `session`, `engine`, and `refused` | Caller-managed; self-contained bytes persist after `session_close` / `engine_close` | Engine-serialized during call |
| `refused` (`ta_tinyscript_buffer *` in `snapshot_request`) | Caller | Optional before `session_snapshot` | Written only on `UNSUPPORTED` during the call | Caller-managed | Engine-serialized during call |
| `snapshot` (`ta_tinyscript_bytes` in `restore_request`) | Caller | Before `session_restore` | Read-only during `session_restore` | Borrowed **for the call only**; caller may free or reuse immediately after `session_restore` returns | Engine-serialized during call |
| `diagnostic->message` (from `restore`) | Static `.rodata` | Set on `restore` failure | Read by caller after failure | Static lifetime (string literal; `name` empty) | Any thread |
| Restored `Session` | Caller (on `Engine`) | Returned by `session_restore` | Used via all `ta_tinyscript_*` session calls | Closed by `ta_tinyscript_session_close` before `Engine` and `Program` | One thread at a time (serialized with `Engine`) |
| `time_zone` (in `restore_request`) | Caller | Before `session_restore` | Read on `Date`/`Temporal` operations | Must outlive restored `Session` (same as `session_open`) | Read-only |
| Prior `ta_tinyscript_step` views on `Engine` | `Engine` (`host_packet`) | Prior `ta_tinyscript_run` | Invalidated by `session_snapshot` (which swaps in & compacts, matching `ta_tinyscript_collect`) and by `session_restore` | Next call on `Engine` | Engine-serialized |

#### Interaction with session states and existing calls

| Session state | `session_snapshot` behavior | State of restored `Session` |
|---|---|---|
| `DONE` / `THROWN` (between calls, no `pending_requests`) | **OK** (default). Preserves `result_bits`/`result_number`/`result_type` and `has_result` so `read_result`/`read_result_cbor`/`read_settled`/`read_exception` work after restore (`file`/`line`/`column` on `read_exception` become empty/`0`). | Between calls, same status and result. |
| Queued `promise_jobs` (between calls) | **OK** (default). Preserves `promise_jobs` and `promise_head`. | Call `ta_tinyscript_run_jobs` as usual. |
| `SUSPENDED` (generator export paused on `yield`) | **OK** (default). Preserves parked frames and `effect.request`. | Call `ta_tinyscript_resume` with same `request` ID, then `ta_tinyscript_run`. |
| `YIELD` (fuel exhausted mid-call) | **OK** (default) when `hot.pending == 0` (preserves parked frames and `fuel_credit`); **`UNSUPPORTED`** (`"paused regexp"`) in v1 when `hot.pending != 0` (`TA_ERROR_PAUSED` mid-RegExp). | Call `ta_tinyscript_run` to continue, or `ta_tinyscript_cancel` / new `ta_tinyscript_call` to abandon. |
| `EFFECT` / `NOTIFY` / `WAITING`, or non-empty `pending_requests` | **`INVALID`** by default; **OK** with `TA_TINYSCRIPT_SNAPSHOT_ALLOW_PENDING` (requires the `ta_executor_collect` `WAITING` preservation fix). `step.message` in `Engine->host_packet` is **not** saved (caller already read or copied it before snapshotting, as with `ta_tinyscript_collect`, `tinyscript.h:460`). | Parked on same effect/wait; caller supplies `ta_tinyscript_reply` for matching request ID(s), then `ta_tinyscript_run`. |
| `TRAP` (unrecoverable trap or failed module start) | **`INVALID`**. | N/A |
| `fresh == true` (opened, module start never ran) | **`OK`** if `input` and `cli_arguments` are empty; **`INVALID`** if non-empty borrowed `input`/`cli_arguments` have not been consumed yet (run module start first). | Fresh session ready for first call. |
| Interaction with `ta_tinyscript_collect` | `session_snapshot` compacts internally by default (`NO_COLLECT` opts out for fixed-workspace callers without compaction scratch). | Restored session starts compact (tight heap sizing via `payload_hint_bytes`). |

### 5. How heap snapshots relate to `read_globals` / `write_globals`

**Do not replace or delete `read_globals` / `write_globals`.** The two
mechanisms solve different problems and belong cleanly side by side:

| Dimension | `session_snapshot` / `session_restore` | `read_globals` / `write_globals` (+ `read_cbor_slot` / `write_cbor_slot`) |
|---|---|---|
| **Primary job** | **Canonical same-version RAM offloading & live checkpointing** | **Portable cross-version value extraction, host inspection & SCXML migration** |
| **Wire format** | Opaque Tinyscript binary (`TSSP`), tied to `program_hash` + `runtime_abi_hash` | Standard definite-length CBOR (`spec/host-protocol-v2.xml`), readable by any language/tool without Tinyscript |
| **Program upgrades (`v1 -> v2`)** | **Refused** (`program_hash` mismatch) | **Supported** (matches globals and `<data>` slots by name; feeds `ta_adapter_migrate`) |
| **What it preserves** | Entire live JS heap: closures, prototypes, classes, `Map`/`Set` (including live iterators), `Date`, `RegExp`, `TypedArray`, cyclic graphs, symbols, ES module bindings, `session_variables` slots, `promise_jobs`, suspended generators, parked frames | Plain CBOR-representable data values on `globalThis`, script `let`/`const` bindings, and named session slots (`declare_name` recreates top-level function declarations) |
| **Host value inspection** | Opaque (must restore into a `Session` to read values) | Direct CBOR map inspectable by the host without running guest code |
| **Requires `declare_name`?** | **No** | **Yes** (for script declarations before `write_globals`, `tinyscript.h:50-58`) |

#### Alternatives considered for `read_globals`

1. **Keep both with this explicit split (recommended):**
   - `session_snapshot` / `session_restore` becomes the canonical offloading
     API (and belongs in `spec/api.xml`'s `core` tier so Node, Swift,
     Kotlin, and WASM bindings expose it).
   - `read_globals` / `write_globals` stays in `c-low-level` for SCXML
     (`tinyscript/datamodel/datamodel.c`) and C embedders extracting global
     data values out of a VM. Nothing in `read_globals` needs breaking
     changes; its honest name from ADR 0024 (`read_globals`, not `snapshot`)
     already anticipates this exact split.
   - **Hybrid upgrade pattern for durable actors:** Hosts can offload idle
     sessions with `session_snapshot` (preserving closures, `Map`, and
     generators) and, when deploying `Program v2`, either keep `Program v1`
     loaded briefly to restore and extract migration data via `read_globals`
     / an exported `migrate()` function, or use `read_globals` directly for
     actors that must migrate without retaining old `Program` binaries.
2. **Deprecate `read_globals` in favor of `session_snapshot`:**
   - **Rejected.** Breaks SCXML cross-version hibernation/migration
     (`tinyscript/datamodel/datamodel.c:1564, 1721`), removes host-side
     value extraction without guest boilerplate, and forces every upgrade
     to keep old `Program` binaries indefinitely.
3. **Simplify `read_globals` by dropping `"a"`/`"d"` (modified/deleted built-ins) now that heap snapshots exist:**
   - **Rejected.** Already implemented and tested for SCXML (`tinyscript.h:535-537`);
     removing fields from an existing API breaks SCXML fidelity on
     cross-version wake for negligible code savings.

## Pros and Cons

**Pros:**
- Unlocks true RAM offloading for real JavaScript/TypeScript sessions
  (closures, XState machines, Pi agents, `Map`/`Set`, suspended generators,
  ES modules) at **~140 B – 5 KiB** per session (~140×–9,800× smaller than
  `quickjs-wasi`).
- Portable across `x86_64`, `arm64`, and `wasm32`, deterministic, and
  memory-safe even on corrupted blobs via O(N) restore validation and
  runtime RegExp recompilation.
- Zero per-event or per-idle-session cost in RAM or instructions.
- Fits ADR 0024's `Program` / `Engine` / `Session` / `Step` model with no
  new runtime noun, ≤3 parameters per C function, and zero hidden
  allocations.
- Leaves `read_globals` / `write_globals` intact for cross-version migration
  and host value extraction.

**Cons:**
- Non-trivial C surface to build and fuzz (~1,400–2,000 LOC encoder +
  validating decoder across 17 `ta_object_kind`s, ~25 record brands, and 5
  frame domains) with an ongoing maintenance duty to keep the per-brand
  validator table synchronized whenever new built-ins are added.
- Tied strictly to the exact `Program` hash and `runtime_abi_hash`: a
  Tinyscript runtime upgrade or program recompile invalidates in-flight
  heap snapshots unless the host retains the old build during drain or
  extracts state via `read_globals` / an app-level export.
- v1 refuses sessions holding live `eval` / `new Function` / `ShadowRealm`
  closures (and `TA_ERROR_PAUSED` mid-RegExp fuel pauses) until v2 lands.
- Restoring a snapshot is slower than a raw `memcpy` because `ta_ordered_table`
  buckets and `ta_key.tail.data` pointers are reconstructed, runtime RegExps
  are recompiled, and structural invariants are validated in O(N) (still
  single-digit microseconds for KiB-sized sessions).

## Open decisions for maintainer review

1. **Suspension scope in v1:**
   - **Option 1 (recommended):** Support idle sessions + queued
     `promise_jobs` + `SUSPENDED` generator exports + `YIELD` (excluding
     `hot.pending != 0` paused RegExps) by default, and gate `EFFECT` /
     `NOTIFY` / `WAITING` / non-empty `pending_requests` behind
     `TA_TINYSCRIPT_SNAPSHOT_ALLOW_PENDING` (with the `ta_executor_collect`
     `WAITING` fix). Cost: adds parked-frame encode/validate (~350–450 LOC)
     up front, but immediately unlocks checkpointing mid-workflow generators
     and paused agent loops.
   - **Option 2:** Idle sessions + suspended generator *objects* only in v1
     (refuse any active call stack); add parked `ta_frame` serialization in
     v2. Cost: smaller v1, but cannot checkpoint `export function*` or
     fuel-yielded runs until v2.
2. **Runtime-compiled code (`eval` / `new Function` / `ShadowRealm`):**
   - **Option 1 (recommended):** Refuse live linked references in v1
     (`UNSUPPORTED`, `"runtime-compiled code"`), and route v2 linked-module
     bundling + `literal_base` remapping into a follow-on packet. Cost:
     faster v1, no compiler/cache coupling, but blocks offloading sessions
     that retain live Zod v4 JIT closures until v2.
   - **Option 2:** Build linked-module bundling into v1 from day one. Cost:
     +500–800 LOC and compile-cache coupling before the base format ships.
3. **Validation trust model:**
   - **Option 1 (recommended):** Full O(N) self-validating restore (all
     per-brand, frame, cycle, and RegExp-recompilation checks above) +
     permanent ASan/UBSan fuzzing gate. Cost: ~600 LOC of validation logic
     and per-brand table upkeep, but guarantees zero C UB even on corrupted
     disk/DB blobs.
   - **Option 2:** Trusted-host-only snapshots (header/program-hash +
     checksum/MAC only, minimal structural checks). Cost: smaller decoder,
     but any bit-flip or compromised store causes C UB in freestanding C11.
4. **`spec/api.xml` tier for `session_snapshot` / `session_restore`:**
   - **Option 1 (recommended):** Place both in the `core` tier so Node-API,
     Swift, Kotlin, and WebAssembly bindings all expose `session.snapshot()`
     and `engine.restoreSession(...)` with conformance vectors. Cost: ~60–100
     LOC per binding.
   - **Option 2:** Start in `c-low-level` and promote to `core` after real
     usage in C / SCXML. Cost: defers binding exposure.
5. **SCXML `tinyscript/datamodel` hibernation policy:**
   - **Option 1 (recommended):** Keep CBOR value hibernation
     (`read_cbor_slot` + `read_globals`) as SCXML's default so cross-version
     chart migration keeps working without retaining old `Program` binaries,
     and optionally add a same-version heap-snapshot hibernation mode later
     for charts that store closures/Maps/generators.
   - **Option 2:** Switch SCXML same-version hibernation to heap snapshots
     immediately and require old `Program` retention for migration.
