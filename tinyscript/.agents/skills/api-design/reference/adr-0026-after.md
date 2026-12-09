# ADR 0026: Ephemeral session offloading and public CBOR API

**Status:** Proposed
**Date:** 2026-12-09

## Context and goal

Tinyscript needs a solid way to **evacuate live sessions out of process RAM
and reload them back** when active or idle sessions exceed available heap,
without forcing guest code to serialize closures, `Map`/`Set`, classes,
generators, or parked call frames by hand.

Measured on `libtinyscript.a` (`x86_64`, Clang 22, post-GC), a canonical
pointer-free binary representation of a live session heap is **140× to
9,800× smaller** than `quickjs-wasi`'s `1.31 MiB` raw (`107 KiB` gz)
snapshot because immutable built-ins live in `Program->image`
(`TA_IMAGE_BASE + k`, `src/image.c`):

| Session workload | Resident RAM | Canonical offload (uncompressed) | vs `quickjs-wasi` raw (`1.31 MiB`) |
|---|---:|---:|---:|
| Counter (`let count = 0`, 1 call) | 1,288 B | ~140 B | ~9,800× smaller |
| Checkout (`2.4 KiB` JSON + closure + 8-entry `Map`) | 14,384 B | ~4.7 KiB | ~290× smaller |
| Mid-call parked host `EFFECT` (2 frames) | 1,280 B | ~402 B | ~3,417× smaller |
| Mid-call `SUSPENDED` `yield*` workflow (22 locals) | 5,376 B | ~1.1 KiB | ~1,240× smaller |

## Whom it serves first, and who pays

- **Serves:** Application developers, capacity planners, and operators
  running many JS/TS sessions beyond RAM, plus C embedders and binding
  authors (Node, Swift, Kotlin, WebAssembly).
- **Cost:** Zero bytes and zero instructions per event or per idle session.
  `ta_tinyscript_program_open` adds one SHA-256 pass over the `.wasm` image
  plus a structural digest of `program->image` (~10–50 µs, 40 B stored on
  `Program`). Library code grows by ~1,300–1,800 LOC of freestanding C11
  (including linked-module bundling and the public CBOR wrapper, tree-shaken
  when unused).
- **Out of scope:** Cross-version durability across `Program` deploys or
  `libtinyscript` upgrades, and persisting live `SharedArrayBuffer` memory.

## Decision

### 1. One guarantee: zero "sometimes fails" surprises

**Every non-trapped JS/TS session offloads and reloads reliably in any state**
(`DONE`, `THROWN`, `YIELD`, `SUSPENDED`, `EFFECT`, `NOTIFY`, `WAITING`,
queued `promise_jobs`, and `fresh`). Callers never have to guess what guest
code did internally:

- **Runtime-compiled code (`eval` / `new Function` / `ShadowRealm` / Zod v4)
  works from day one.** Any reachable `ta_linked_instance` referenced by
  live `TA_LINKED_FLAG` closures (`linked.c:161-166`), linked string
  literals (`>= TA_LINKED_BASE`), bridge frames, or linked `literal_layouts`
  is bundled as compiled bytecode inside the offload image and reloaded with
  a remapped `literal_base` into the target `Engine`'s compile cache.
- **Mid-RegExp fuel pauses (`hot.pending != 0`) work from day one.** Backtrack
  state and pattern `(source, flags)` are serialized so a `YIELD` never
  randomly fails to offload because fuel expired inside `regexp-vm.c`.
- **Host-pending states (`EFFECT`, `NOTIFY`, `WAITING`, `pending_requests`)
  always offload** with no opt-in flag. Reload restores the session to the
  exact same state and request ID so the host replies and keeps running.
  (Includes the prerequisite 1-line fix in `realm.c:2856` so
  `ta_executor_collect` does not abandon `TA_TINYSCRIPT_WAITING`.)
- **`fresh` sessions** capture any unconsumed `input` / `cli_arguments`
  bytes inside the offload image rather than refusing.
- **Only two refusals exist:** dead `TRAP`ped sessions (`INVALID`) and
  sessions holding a live `SharedArrayBuffer` handle after compaction
  (`UNSUPPORTED`, `"shared memory"` — which can only occur when the host
  explicitly enabled shared-memory callbacks).

### 2. Strictly ephemeral: hard to misuse as a database

**Why offloading cannot be durable (even with embedded Program `.wasm` ROM):**
A live session references runtime-owned state compiled into `libtinyscript`,
not into the user `.wasm`: `builtins-bc.inc` (`src/builtins-bc.c`),
sequential `TA_IMAGE_BASE + k` intrinsic handles (`src/image.c:214-262`),
`TA_NATIVE_*` IDs, `ta_brand` internal widths, and private driver step enums.
Even `.wasm` `tinyscript.*` custom sections are version-gated across runtime
releases (`src/wasm.c:811-940`). Embedding a 50 KiB – 2 MiB ROM per 140 B –
5 KiB session also destroys the size win and freezes unpatched user code.

**The documented path to durability is the same as any normal program:**
extract a serializable value from the old session (through the Host Protocol
or an export call) and start a new session by passing that value to an
entrypoint function. Guest code owns its durable schema explicitly.

**Four structural guardrails against database abuse:**
1. **Ephemeral naming:** `ta_tinyscript_session_offload` /
   `ta_tinyscript_session_reload` (never `snapshot` / `restore`).
2. **Dedicated `TA_TINYSCRIPT_STALE` status** (distinct from
   `TA_TINYSCRIPT_INVALID` corruption) on any `format_version`,
   `runtime_abi_hash`, `program_hash`, or `scope_key` mismatch — forcing
   every caller and binding to write a cold-start recovery path.
3. **Optional 32-byte `scope_key` (HMAC-SHA-256) in freestanding C11:**
   `libtinyscript` has no OS entropy (`tinyscript/src/` never calls OS
   CSPRNG). Passing a `scope_key` both binds the blob's lifetime and
   authenticates it (`NULL` uses unkeyed SHA-256 integrity).
4. **Random per-process default `scopeKey` in hosted bindings** (Node, Swift,
   Kotlin, Python): generated from the OS CSPRNG at startup so accidental
   database persistence fails on the developer's very first local restart.
   Deliberate same-deploy Redis handoff or mobile background caching passes
   an explicit `scopeKey`.

### 3. Wire format and trusted-swap footgun protection

A live session heap contains native-width C pointers (`ta_object`,
`ta_record`, `ta_ordered_table`, `ta_key.tail.data`, `ta_frame`, ASLR
pointers into `Program`/`.rodata`), so a raw `memcpy` dump will not work.
Offload writes a **canonical, little-endian, pointer-free binary (`TSOF`)**:
fixed header (`magic`, `format_version`, `flags`, `runtime_abi_hash`,
`program_hash`, counts), scalar session state, sparse live handles (`1..N`,
reusing `heap.c`'s 17-kind walk), parked frames (constants reloaded from
`fn->constants`), reachable linked modules, and a 32-byte HMAC-SHA-256 /
SHA-256 trailer.

**Trust model (trusted swap data with footgun protection):** Do not build a
~600-LOC untrusted-adversary per-brand validator. Reload verifies the 32-byte
HMAC/SHA-256 trailer and stream bounds, plus six mandatory non-adversarial
guards:
1. **Complete `runtime_abi_hash`:** combine a build-time hash of
   `builtins-bc.inc` and all runtime ABI enums/layouts with a structural
   digest of `program->image` (`TA_IMAGE_BASE + k` handle kinds/brands)
   computed in `ta_tinyscript_program_open`.
2. **Host/Engine config checks:** verify `slot_count` (when nonzero),
   `frame_count <= engine->frame_limit`, compile-cache availability when
   linked modules are present, and buffer disjointness.
3. **Transactional `TA_TINYSCRIPT_LIMIT` rollback:** on OOM or workspace
   exhaustion mid-reload, free all temporary blocks and leave
   `engine->realms` and `engine->current` untouched.
4. **Cross-arch & cache hygiene:** size target heaps from the reloading
   architecture's structs (never trust a 32-bit byte hint as a 64-bit cap),
   serialize `ta_bigint.limbs` little-endian, canonicalize hardware NaNs
   (`0x7ff8000000000000`), clear `TA_WELL_KNOWN_REGEXP_CACHE`, recompile
   runtime `RegExp`s from `(source, flags)`, and preserve
   `ta_ordered_table.ordinals` whenever non-NULL (`collection.c:158-191`).
5. **Debug/CI assertions:** run full structural invariant assertions under
   debug/sanitizer builds to catch encoder/decoder skew immediately.

### 4. Proposed C11 API and lifetimes

No new runtime noun (fits [ADR 0024](0024-tinyscript-api-and-binding-architecture.md)
and the ≤3-parameter rule); both operations belong in `spec/api.xml`'s `core`
tier:

```c
typedef enum {
    TA_TINYSCRIPT_OFFLOAD_DEFAULT = 0,
    /* Skip pre-offload compaction (dead objects stay in the image). */
    TA_TINYSCRIPT_OFFLOAD_NO_COLLECT = 1u << 0,
} ta_tinyscript_offload_flags;

typedef struct {
    uint32_t flags;
    const uint8_t *scope_key; /* Optional 32-byte HMAC-SHA-256 key; NULL: SHA-256. */
} ta_tinyscript_offload_request;

/* Non-destructive; compacts first unless NO_COLLECT.
 * OK: output->length = bytes written.
 * LIMIT: output->length > capacity gives exact needed bytes; 0 = compaction scratch full.
 * UNSUPPORTED: live SharedArrayBuffer.  INVALID: TRAPped session or bad/overlapping args. */
ta_tinyscript_status ta_tinyscript_session_offload(
    ta_tinyscript_session *session,
    const ta_tinyscript_offload_request *request,
    ta_tinyscript_buffer *output);

typedef struct {
    const ta_tinyscript_program *program;     /* Borrowed; must match program_hash. */
    ta_tinyscript_engine *engine;             /* Borrowed; outlives session. */
    ta_tinyscript_buffer workspace;           /* Exclusive workspace or {NULL, cap, 0} for allocator. */
    const ta_tinyscript_time_zone *time_zone; /* Borrowed for session's life; NULL: UTC. */
    ta_tinyscript_bytes image;                /* Borrowed for this call only. */
    const uint8_t *scope_key;                 /* Must match offload scope_key (32 B or NULL). */
    uint32_t slot_count;                      /* 0: accept image's count; nonzero: require exact match. */
    uint32_t flags;                           /* Reserved (0). */
} ta_tinyscript_reload_request;

/* Transactional reload. Returns OK, STALE, INVALID, LIMIT, or UNSUPPORTED. */
ta_tinyscript_status ta_tinyscript_session_reload(
    const ta_tinyscript_reload_request *request,
    ta_tinyscript_session **session,
    ta_tinyscript_diagnostic *diagnostic);
```

- **Lifetimes:** `scope_key` and `image` are borrowed for the call only;
  `output` is caller-owned; `diagnostic->message` is static `.rodata`;
  `time_zone` must outlive the reloaded `Session`; both calls invalidate
  prior `Engine->host_packet` step views (matching `ta_tinyscript_collect`).

### 5. Two-pillar value model and public freestanding CBOR API

Generic Tinyscript uses **two orthogonal mechanisms**:
1. **Host Protocol (+ `ta_tinyscript_call` / `ta_tinyscript_read_result_cbor`)**
   for all durable state, host I/O, and cross-version value exchange. Widen
   `ta_tinyscript_read_result_cbor` (`realm.c:3115`) to accept `DONE`,
   `SUSPENDED` (yielded objects), and `THROWN` values.
2. **`session_offload` / `session_reload`** strictly for temporary RAM spill.

**Expose freestanding CBOR in the public C API (`ta_tinyscript_cbor_*`):**
So C embedders never need a third-party CBOR library to speak the Host
Protocol or encode/decode `call` arguments and results, expose Tinyscript's
freestanding CBOR codec (`src/wire.h`, modeled on
`tinyactors-core/include/tinyactors/cbor.h`, zero hidden allocation, ≤3
parameters): a streaming writer over `ta_tinyscript_buffer`, a flat token /
cursor decoder returning byte views, and host-protocol v2 frame helpers.

**`read_globals` / `write_globals` / `read_cbor_slot` / `write_cbor_slot`:**
Stop positioning them as Tinyscript's offloading or general value-extraction
API; keep them quietly in `c-low-level` for fixed-slot/classic-script C
embedders, unexposed in managed bindings and general docs.

## Pros and Cons

- **Pros:** Zero-surprise offloading across every real JS/TS feature (Zod v4
  `new Function`, mid-RegExp fuel pauses, generators, host-pending calls) at
  ~140 B – 5 KiB; structurally hard to mistake for durable storage; no
  third-party CBOR dependency in C; zero per-event or idle-session cost.
- **Cons:** ~1,300–1,800 LOC including linked-module bundling; reloading a
  session with live `eval` closures requires `compile_cache_bytes > 0` on
  the target `Engine`; unkeyed blobs forged by an attacker who already owns
  the host's swap store are outside the trust boundary (mitigated by
  `scope_key` HMAC).
