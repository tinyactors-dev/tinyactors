# Worked Example: ADR 0026 Walkthrough (Steps 1 to 7)

This walkthrough traces how the seven-step API design process transformed `docs/adr/0026-tinyscript-session-snapshots.md` from `reference/adr-0026-before.md` (776 lines, fragile v1 with four random refusal cases) into `reference/adr-0026-after.md` (220 lines, zero-surprise contract and hard-to-misuse guardrails).

## Step 1: Challenge the motivating claim

- Trigger: The landing page claimed sessions offloaded in `"~200 B"` while comparing against `quickjs-wasi`.
- Check: Reading `tinyscript/include/tinyscript.h` showed `ta_tinyscript_read_globals` only saves plain CBOR-serializable globals (refusing closures, `Map`/`Set`, and ES module bindings), and running an empirical Node.js probe on `quickjs-wasi@3.7.1` measured `1.31 MiB` raw (`107 KiB` gzipped) linear-memory snapshots.
- Question produced: Can Tinyscript snapshot a full live JS/TS session heap compactly?

## Step 2: Audit the code and run a measurement spike

- Initial hunch: `"~95% of a compacted session is pointer-free raw bytes"`, suggesting a near-raw heap dump.
- Codebase audit + `libtinyscript.a` spike: Disproved the pointer-free hunch (`ta_object`, `ta_record`, `ta_ordered_table`, `ta_key.tail.data`, `ta_frame`, and ASLR pointers into `Program`/`.rodata` fill the heap), while measuring real post-GC sizes of ~140 B (counter), ~4.7 KiB (2.4 KiB checkout order with closure + `Map`), ~402 B (parked `EFFECT`), and ~1.1 KiB (parked `yield*` generator) in a canonical pointer-free binary format, 140× to 9,800× smaller than `quickjs-wasi`.

## Step 3: Run an independent adversarial review

- Fresh read-only review against `tinyscript/src/` exposed concrete traps before any code was written:
  - `TA_LINKED_FLAG` closures split a raw 64-bit `ta_linked_instance *` pointer across `cells[]` (`linked.c:161-166`).
  - `TA_WELL_KNOWN_REGEXP_CACHE` leaks `Engine->hot.field_epoch`, runtime RegExps store unchecked VM bytecode, and `hot.pending` stores unchecked backtrack tuples.
  - `ta_ordered_table.ordinals` is live semantic state for active `Map`/`Set` iterators (`collection.c:158-191`), not rebuildable hash overhead.
  - `ta_executor_collect` silently calls `ta_abandon` on `TA_TINYSCRIPT_WAITING` sessions (`realm.c:2855-2861`).
  - The draft `runtime_abi_hash` missed `ta_build_intrinsics`'s sequential `TA_IMAGE_BASE + k` allocation order (`image.c:214-262`) and private driver step enums.

## Step 4: Test the "make it durable" extension and enforce the boundary structurally

- Tempting extension: Embed the user's compiled `.wasm` Program ROM inside the offload blob to make it durable across upgrades.
- Hard refutation: Runtime-owned tables (`builtins-bc.inc`, `TA_IMAGE_BASE + k`, `TA_NATIVE_*`, `ta_brand` widths, driver step enums) and `.wasm` `tinyscript.*` custom section versions (`wasm.c:811-940`) all change across `libtinyscript` releases, and embedding a 50 KiB to 2 MiB ROM inside a 140 B to 5 KiB offload destroys the size advantage while freezing unpatched code.
- Structural guardrails added (replacing doc warnings):
  - Renamed `session_snapshot` / `session_restore` to `ta_tinyscript_session_offload` / `ta_tinyscript_session_reload`.
  - Added dedicated `TA_TINYSCRIPT_STALE` (distinct from `TA_TINYSCRIPT_INVALID` corruption) so callers must write a cold-start recovery branch.
  - Added an optional 32-byte `scope_key` (HMAC-SHA-256) in freestanding C11, with hosted bindings generating a random per-process default `scopeKey` at startup so accidental database persistence breaks on the first local restart.

## Step 5: Match complexity to the real threat model

- Real threat model: Trusted host swap data beyond available RAM, not hostile user-supplied blobs.
- What changed: Cut the ~600-LOC untrusted-adversary per-brand validator and its ongoing maintenance table, while keeping HMAC-SHA-256 / SHA-256 integrity checks plus the non-adversarial guards surfaced in Step 3 (complete `runtime_abi_hash` including `ta_build_image` digest, `slot_count` / `frame_limit` checks, transactional `TA_TINYSCRIPT_LIMIT` rollback, cross-arch sizing/NaN/BigInt hygiene, and debug/CI assertions).

## Step 6: Collapse overlapping APIs and close adjacent ergonomic gaps

- Caller audit: Outside `tinyscript/datamodel/`, tests, and `bench/memory/`, zero callers used `read_globals` / `write_globals` / `read_cbor_slot` / `write_cbor_slot`, and `read_globals` does not even capture ES module bindings.
- Consolidation: Removed all SCXML-specific framing and established two orthogonal pillars for generic Tinyscript: Host Protocol (+ `call` / `read_result_cbor`) for durable state (start a new session with extracted serializable values), and `offload` / `reload` strictly for temporary RAM evacuation.
- Adjacent ergonomic gaps closed: Exposed Tinyscript's freestanding CBOR codec (`ta_tinyscript_cbor_*`) in the public C API so callers never need a third-party CBOR library, and widened `ta_tinyscript_read_result_cbor` (`realm.c:3115`) to read `SUSPENDED` yielded objects and `THROWN` values alongside `DONE`.

## Step 7: Eliminate "sometimes fails" caveats and distill the spec

- Before (`adr-0026-before.md`, 776 lines): Four internal conditions made `snapshot()` randomly fail on ordinary JS/TS code (live `eval` / `new Function` / Zod v4 closures deferred to v2, mid-RegExp fuel pauses refused, host-pending states refused without `ALLOW_PENDING`, and `fresh` sessions with unconsumed input refused).
- After (`adr-0026-after.md`, 220 lines): Pulled linked-module bundling, paused RegExp serialization, host-pending states, and `fresh` input capture into v1 so every live JS/TS session offloads reliably (only dead `TRAP`ped sessions and live `SharedArrayBuffer` handles refuse), removed `ALLOW_PENDING` and `refused` clutter, and cut the document by 72%.
