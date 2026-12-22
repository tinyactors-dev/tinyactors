# Tinyscript runtime and compiler optimizations

Tinyscript optimizes one [typed machine representation](machine.md) before
emitting the selected target. Source functions and generated code go through
`ta_ir_prepare`: optional optimization, required representation conversion,
optional cleanup and expression sharing, then required verification. See
[`ir.md`](ir.md#preparation-and-verification) for that order, the generated
operation tables and the implemented passes. Neither backend needs an
optimization to make its input valid.

IR rewrites can benefit both targets; register allocation, fused bytecode
instructions, interpreter dispatch and executor caches are native-runtime
work. The bytecode backend writes direct [TSB](native-image.md), not a
WebAssembly wrapper. The WebAssembly backend owns instruction selection,
shadow roots and compiled continuations; it does not attach bytecode for
suspending functions. Its engine's fuel limit is not the native VM's
resumable instruction budget. The CLI runs WebAssembly with Wasmtime; see
[`compiler.md`](compiler.md#after-the-compiler-preparation-and-the-interpreter)
for its host limitations and [`wasm-host.md`](wasm-host.md) for the runtime ABI.

The measurements below record a specific comparison of the native register
interpreter (`ta_run_bc`) with Expo's Ibex bytecode interpreter
(`standalone-v0.1.1`, pure C `dispatch.c` without `--aot`). They extend
[the Phase p7 Callgrind profile](audits/compiler-p7.md). Baseline causes and
candidate designs describe that comparison's starting point, not missing
features in the current engine. The [implemented results](#implemented-results-tracks-14-integrated-on-main)
record which parts were retained and which were skipped. These numbers are
not measurements of the unified machine pipeline or the Wasmtime CLI.

## Measured native baseline and constraints

On Linux x64 (median of 11 warm calls after 2 warmups, identical esbuild bundles and Node.js-verified checksums), Ibex's pure bytecode interpreter runs 1.06× to 2.88× faster than native Tinyscript across all nine npm libraries:

- React 19 (`server.edge`): 3.49 ms vs. 10.06 ms (2.88×)
- XState v6: 13.41 ms vs. 27.12 ms (2.02×)
- Preact 11 SSR: 9.96 ms vs. 18.30 ms (1.84×)
- Zod v4: 2.16 ms vs. 3.27 ms (1.51×)
- Marked: 9.45 ms vs. 13.06 ms (1.38×)
- Valibot: 1.12 ms vs. 1.54 ms (1.38×)
- Semver: 19.12 ms vs. 25.12 ms (1.31×)
- Diff: 19.63 ms vs. 23.51 ms (1.20×)
- YAML: 50.87 ms vs. 53.72 ms (1.06×)

On 1,000 live sessions in round-robin, Ibex switches at 1.39 µs per event (718,400 events/s) against Tinyscript's 3.38 µs per event (295,666 events/s, 2.4×), while Ibex uses 207 KiB/VM active RSS against Tinyscript's 2,368 B/session (497 B idle).

Native-runtime optimizations preserve these invariants; the WebAssembly
host has a separate execution and suspension contract:

1. **Freestanding C11 for native and `wasm32-freestanding`:** compiles cleanly under `-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic` (`mise/lib/tinyscript/build.rb`) with no OS-only allocator assumptions.
2. **Shared executor, zero idle session IC overhead:** one `ta_tinyscript_executor` per host thread; parked sessions keep only `ta_session_kept` (~120 B) plus packed live heap via `ta_tinyscript_allocator`, and offload/reload as values in TSOF/CBOR ([memory.md](memory.md)).
3. **Exact deterministic resumable fuel:** `ta_tinyscript_run(session, fuel, &step)` enforces exact instruction budgets down to `fuel = 1` (`include/tinyscript.h`, `tests/embedding/syntax.c` `fuel()`).
4. **Zero-JIT, runtime compiler kept, no C→guest reentry:** native C fast paths never invoke guest JavaScript; accessors, Proxies, patched prototypes, or user callbacks fall back cleanly to the `builtins/*.ts` bytecode path.

---

## Baseline findings and candidate designs

This section keeps the measured causes and the alternatives considered for
the four integrated tracks. The implementation summary below is authoritative
where a candidate differs from what was retained.

### Track 1: Shape-preserving C fast paths (`Object.assign`, spread/rest, `for..in`, `call`/`apply`) and guarded Array HOF inlining

**Target gap:** React 19 (2.88×), XState v6 (2.02×), Preact 11 (1.84×), and Diff (1.20×).

**Measured causes in Tinyscript:**

- **Object spread demotes plain objects to hash tables:** `ta_object_spread` (`src/own-property.c`) inserts every copied property via `ta_record_define` → `ta_record_store` (`src/object.c`), bypassing `ta_put_data_field` and `hot.shape_steps`. Every `{ ...context, total: ... }` or `{ ...props }` with three or more fields becomes a `TA_RECORD_TABLE`, so every subsequent field read misses `layout_fields` and `site_reads`.
- **Object rest deletes keys one by one:** `ta_object_rest` (`src/own-property.c`) copies all properties via `ta_object_spread` and then calls `ta_delete_property` for each excluded key, tearing down the layout instead of cloning directly into the target shape.
- **`Object.assign` has no C fast path:** `src/native.c` unconditionally boxes the target, allocates an arguments `ta_array`, and enters `ta_start_own_driver`, which enumerates keys into a second array and loops in bytecode.
- **Array HOFs fall back to `builtins/array.ts` on allocating callbacks:** `ta_visit_fast` (`src/visit-fast.c`) requires `ta_bc_fast_shape` (`src/load-bc.c`), which rejects any callback that allocates objects/arrays/closures, writes properties, or calls non-fast functions (such as `ORDERS.map((o) => React.createElement(...))`). Those calls allocate a 4-slot `resume` array and cross into `TA_BUILTIN_BC_ARR_VISIT` with a per-element cross-module dispatch.
- **`for..in` hits per-key slow intrinsics:** `src/lower-tree-statement.c` lowers `for..in` to IR loops calling `OBJECT_PROTOTYPE`, `OWN_ENUMERABLE`, and `OBJECT_KEYS` through slow intrinsics (#1, #3, and #4 hottest slow intrinsics in Preact).
- **`Function.prototype.call` and `apply` have no inline forwarding:** `TA_BC_DISPATCH_CALL` (`src/interpreter.c`) lacks an inline path for `TA_NATIVE_PROTO_FUNCTION_CALL` and `TA_NATIVE_PROTO_FUNCTION_APPLY`, sending every call through `ta_bc_dispatch_slow` → `ta_call_window` → `ta_start_frame_padded`.

**Design:**

1. Route plain-record `ta_object_spread`, `ta_object_rest`, and a new zero-safepoint `Object.assign` C fast path through shared shape cloning and executor-owned shape-transition caches (`(dst_shape, src_shape) → (out_shape, slot_map)` and `(src_shape, excl[]) → (out_shape, src_slots)`), falling back to the bytecode path on accessors, Proxies, non-extensible targets, or read-only fields.
2. Add compile-time guarded Array HOF inlining in `ta_ir` for `arr.{map,filter,some,every,forEach,reduce}(inlineCb[, init])`: guard on dense `TA_ARRAY` + unmodified `Array.prototype.<hof>` and `Symbol.species` (`ta_elements_plain`), lower to a normal `ta_ir` index loop (preserving fuel, GC safepoints, exceptions, and `--target wasm`), and fall back to the standard method call on guard miss.
3. Add an executor-owned `for..in` enumerable key cache keyed by `(shape_identity, prototype, field_epoch)` for plain shaped objects with keyless prototype chains.
4. Forward plain `Function.prototype.call` and `apply` inline inside `TA_BC_DISPATCH_CALL` to the existing guest frame-push and native fast-call paths without C recursion.

---

### Track 2: Inline 2–4-way per-site PICs, call-site ICs on `ta_tinyscript_executor`, and narrowed cross-session prototype epoch

**Target gap:** Zod v4 (1.51×), XState v6 (2.02×), Semver (1.31×), YAML (1.06×), and 1,000-session round-robin switching (2.4×).

**Measured causes in Tinyscript:**

- **Property site cache is 1-way and out-of-line:** `TA_BC_VALUE_READ_FIELD` and `TA_BC_PROPERTY_READ` (`src/interpreter.c`) probe 1-way `layout_fields[256]` (own shaped fields only), miss on every inherited prototype method read, probe per-instance `hot.fields[512]` (which misses on every new instance), and only check 1-way `hot.site_reads[512]` inside `noinline ta_bc_record_read` (7.3%–11.3% Ir on Zod, XState, and YAML).
- **No call-site inline cache:** `TA_BC_DISPATCH_CALL` (`src/interpreter.c`) resolves every closure via `ta_session_object_at` and `table->slots[slot]` (97k calls in Semver, 300k in YAML) and scans `dispatch_hook_natives` plus ~20 native branches before falling into `ta_bc_dispatch_slow` (6.6%–17.0% inclusive).
- **Encoding constraint:** `ta_bc_op.aux` currently stores the slow-path import/dispatch slot (`src/load-bc.c`), and `ta_bc_op.c` is used on `TA_BC_PROPERTY_WRITE` and `TA_BC_DISPATCH_CALL`. Executor-side IC tables can index by `(uintptr_t)ip >> 3` (matching `ta_site_read_at` in `src/builtin.h`), or `aux` can be freed on the property opcodes by deriving the fallback intrinsic ID from `ip->opcode` in `ta_bc_intrinsic_slow`.
- **Session switches wipe shared image-prototype caches:** `ta_clear_caches(executor, same_module=true)` (`src/realm.c`) calls `ta_invalidate_fields` (`src/builtin.h`), bumping `field_epoch` and invalidating `site_reads`, `inherited`, `array_fields`, `string_fields`, `collection_fields`, `plain_chain`, and `array_methods` on every round-robin event even when both sessions run the same unpatched program.

**Design:**

1. Replace the out-of-line 1-way `site_reads` probe with an inline 2- or 4-way per-site PIC on `ta_tinyscript_executor` (0 B idle session overhead) handling own inline fields, own overflow fields, prototype-chain holder+slot reads, absent (`undefined`) reads, and a 2-way set-associative megamorphic fallback.
2. Add an executor-owned monomorphic call-site IC for `TA_BC_DISPATCH_CALL` caching resolved guest targets (closure handle → `ta_prepared_function *` within epoch, or direct slot) and resolved unhooked native routes.
3. Split a `program_proto_epoch` from the per-session `field_epoch` that survives same-module session switches **strictly** when `!builtins_patched && override_mask == 0 && !guest_intrinsics`, and **only** for entries whose inputs and outputs are immutable across sessions: image-heap prototypes (`parent > TA_IMAGE_BASE`), literal layouts (`layout & 0x80000000`), and session-independent values (`TA_NATIVE`, primitives, `TA_VOID`, or image handles `> TA_IMAGE_BASE`). Session-created prototypes (`class Foo {}`, `Object.create(proto)`) stay on the per-session `field_epoch`, because mutating them sets neither `builtins_patched` nor `override_mask` and session handle IDs collide across sessions.

---

### Track 3: Computed-goto threaded dispatch in `ta_run_bc`

**Target gap:** Dispatch loop head accounts for 9.3%–20.9% of Callgrind Ir across all nine libraries, plus indirect-branch BTB mispredictions that Callgrind does not count.

**Design:**

- Compile `ta_run_bc` (`src/interpreter.c`) with computed-goto threaded dispatch (`goto *jt[ip->opcode]`) on Clang and GCC when `!defined(__wasm__)`, falling back cleanly to the portable `switch` loop on `wasm32-freestanding` and other compilers.
- Keep `-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic` clean by wrapping `ta_run_bc` in `#pragma GCC diagnostic push` / `ignored "-Wgnu-label-as-value"` (Clang) or `"-Wpedantic"` (GCC) / `pop` (verified on pinned Clang 22; `__extension__ goto *` is a C11 syntax error and does not work).
- Replicate the fuel check and `goto *jt[ip->opcode]` inside a `TA_BC_NEXT` macro at each handler tail so each of the 93 opcodes gets its own BTB slot instead of collapsing back into one shared loop-head branch.
- Gate landing on real wall-clock and `perf stat` branch-miss / I-cache measurements across the nine libraries and microbenchmarks (not Callgrind Ir alone).

---

### Track 4: Compact shaped 1–2-field object literals and lean dense `ta_array` headers

**Target gap:** Allocation bandwidth and GC pressure (`ta_collect_under_pressure` is 9.8% of Zod, 8.7% of Preact, 8.6% of `orders.js`) and active session memory density, without touching 64-bit NaN-boxing or TSOF.

**Measured causes in Tinyscript:**

- **2-field object literals cost more than 2× a 3–4-field literal:** Because `TA_INLINE_FIELDS = 2` and `sizeof(ta_map_pair) = 48` B (`ta_key` 40 B + `value` 8 B, `src/collection.h`), `TA_BC_SHAPE_LITERAL` (`src/interpreter.c`) puts 1- and 2-field literals on the unshaped `ta_map_pair` path even though they already have an immutable `literal_layouts` shape. A 2-field literal `{ a, b }` allocates `64 (ta_record) + 96 (2 × ta_map_pair) + 24 (ta_object) = 184 B` (versus `88 B` for a 3- or 4-field shaped literal) and misses `layout_fields` and `site_reads` on every read.
- **Dense arrays embed a 64-byte `Map`/`Set` hash table:** `ta_array` (`src/builtin.h`) embeds `ta_ordered_table elements` (`sizeof(ta_array) == 88 B`, `112 B` with `ta_object` before any elements), carrying 36+ bytes of unused hash-table fields (`ordinals`, `last_ordinal`, `buckets`, `entries`, `mapped`, `weak`, `used`) on every dense array.

**Design:**

1. Emit 1- and 2-field literals in `TA_BC_SHAPE_LITERAL` (and shaped records in `src/object.c`) as `TA_RECORD_SHAPED`, eliminating the 96 B pair allocation for `{ a, b }` and putting 1–2-field objects onto the shaped IC fast path. Audit whether `ta_record` itself can drop or shrink its inline `ta_map_pair` union arm once shaped records cover small literals.
2. Split `ta_array` into a lean dense header (`values`, `length`, `capacity`, `prototype`, flags, plus an optional `ta_ordered_table *sparse` allocated only when an array becomes sparse or receives non-index properties), shrinking dense `ta_array` from 88 B toward ~32–40 B while keeping `bench/memory`, GC tracing (`src/heap.c`), and TSOF (`src/offload.c`) clean.

---

## Checked and dropped (do not adopt from Ibex)

- **Backedge-and-call-only fuel (`--budget`):** Rejected. Violates `include/tinyscript.h`'s exact per-instruction fuel contract and breaks `tests/embedding/syntax.c` (`fuel()` tests exact instruction conservation for every budget from 1 to 80) and `d-native-fuel`. Pre-summed basic-block fuel was also rejected: JS basic blocks average 3–4 bytecode ops and most ops can throw, GC, pause, or yield an effect, requiring prefix-cost rollback tables for ~1–2% Ir.
- **Removing `ta_fill_frame` constant copying or adding high-bit constant register addressing:** Not adopted in this comparison. Moving constants out of `frame->locals` into `TA_BC_CONST` slowed loops in the measured design; high-bit register addressing (`reg & 0x80`) halved the 255-register window and added a branch/cmov to every operand read across the then-93 opcodes. This is a baseline result, not a statement of current packet status or a measurement of a future allocator.
- **Contiguous 4 MiB+ `mmap` cage with direct `cage + off` pointers:** Rejected. Violates freestanding C11, `wasm32-freestanding`, `ta_tinyscript_allocator`, and `g-memory` (207–255 KiB/VM vs. 497 B idle / 2,368 B active).
- **Per-VM private `Pic4` arrays:** Rejected. Violates `g-memory` and `d-session-kept`; all inline caches in Tinyscript must live on `ta_tinyscript_executor`.
- **32-bit `SmallValue` heap compression:** Rejected. Coupled to a contiguous 32-bit cage and heap-boxes non-SMI doubles, adding allocation and pack/unpack churn across the interpreter and TSOF; Track 4 captures major heap density gains without touching `ta_binary64`.
- **`ibex-aot` (C11 codegen + clang):** Rejected. Outside Tinyscript's zero-JIT freestanding design (Tinyscript already has Backend B `--target wasm` and `src/wasm-merge.c`), and Ibex's measured 1.06×–2.88× lead comes from its pure bytecode interpreter without `--aot`.

---

## Implemented results (Tracks 1–4 integrated on `main`)

All four adopted tracks landed as independent commits on `main` above `996af7855`:

1. **Track 4 — Lean `ta_array` and 2-field shaped records:** Shrunk `ta_array` from 88 B to 48 B (`values`, `sparse`, `prototype`, `count`, `capacity`, `length`, `concat_high`, flags), allocating `ta_ordered_table *sparse` lazily only for sparse arrays or non-index properties, and fixed two pre-existing sparse-array bugs (`Object.freeze` on sparse arrays and regexp capture group reads; regression suite in `tests/array-sparse.js`). Kept 1-field records in `record->pair` (saving 0 B to shape and avoiding `ta_extend_shape` churn) while promoting at 2 fields via `hot.shape_steps` (saving 96 B/object on `{ a, b }`).
2. **Track 2 — Inline 2-way `site_reads[512]`, `call_sites[512]`, and narrowed `program_epoch`:** Added executor-owned inline 2-way polymorphic read caches (probed after `layout_fields`, which outperformed site-first probing by 0.5%–2.9% Ir across all 9 libraries) and a 512-entry call-site IC, plus `program_epoch` / `shared_epoch` sharing across clean same-program session switches. Review caught and fixed two soundness bugs with regression tests in `tests/embedding/sessions.c`: clearing `executor->module` / `executor->program` and bumping `program_epoch` when the last session closes (preventing ABA reuse when a new program is prepared at the same address), and refreshing `shared_epoch` in `offload.c` immediately after restoring `builtins_patched`.
3. **Track 1 — Shape-preserving spread/rest/assign, `for..in`, `call`/`apply`, and guarded Array callback loops:** Preserved shapes in object spread/rest (`ta_take_layout`, `ta_copy_data_properties`) and plain `Object.assign` (`ta_assign_data_properties`), added `for..in` (`ta_bc_own_answer`) and guest `call`/`apply` (`ta_bc_forward_guest`) fast paths, and lowered inline-callback `Array.prototype.{forEach,map,filter,some,every,reduce}` calls in `ta_ir` to a guarded loop gated by `TA_INTRINSIC_ARRAY_PLAIN_VISIT` (id 640). Profiled and skipped `Object.assign` / `for..in` caches (negligible Ir share vs. GC-rooting complexity). Review caught and fixed a mid-loop Proxy `has`-trap omission by routing `TA_INTRINSIC_ARRAY_HAS` through `TA_INTRINSIC_PROPERTY_HAS` when `has_prototype_proxies` is set (regression check in `tests/cases/builtins.xml`).
4. **Track 3 — Computed-goto threaded dispatch in `ta_run_bc`:** Single-sourced all 93 handlers with `TA_BC_CASE` / `TA_BC_NEXT` under `__GNUC__ && !__wasm__` (keeping the portable `switch` fallback on `wasm32-freestanding`), with an empty `__asm__ volatile("")` barrier before `goto *handlers[ip->opcode]` so Clang preserves distinct indirect jumps per handler and a single threaded entry into the handler table, narrowed to `-Wgnu-label-as-value` on Clang.

### Combined measurements (`996af7855` → integrated `main`, Linux x64, Clang 22 `-O2`)

**Nine real npm libraries** (interleaved median of 7 rounds, each median of 11 warm calls; Callgrind Ir over 13 full calls; exact Node.js checksum parity):

| Library | `996af7855` (ms) | Combined (ms) | Wall Δ | Speedup | Callgrind Ir Δ |
|---|---:|---:|---:|---:|---:|
| Semver | 25.266 | 22.023 | −12.84% | 1.147× | −8.96% |
| Zod v4 | 3.304 | 2.880 | −12.83% | 1.147× | −7.24% |
| Preact 11 | 15.843 | 14.239 | −10.12% | 1.113× | −9.47% |
| React 19 | 9.869 | 9.035 | −8.45% | 1.092× | −8.01% |
| Valibot | 1.278 | 1.194 | −6.57% | 1.070× | −7.40% |
| XState v6 | 26.875 | 25.256 | −6.02% | 1.064× | −12.16% |
| YAML | 53.095 | 50.793 | −4.34% | 1.045× | −5.67% |
| Diff | 25.250 | 24.232 | −4.03% | 1.042× | −7.76% |
| Marked | 16.003 | 15.864 | −0.87% | 1.009× | −5.47% |
| **Geomean** | — | — | **−7.42%** | **1.080×** | **−8.0%** |

**Microbenchmarks (`Build::BENCHMARKS`, Callgrind Ir):** all 18/18 workloads improved with zero regressions (`calls` / `scalar` −26.37%, `reconnect` −24.11%, `checksum` −21.98%, `dispatch` −19.80%, `recent` −15.38%, `policy` −12.67%, `deadline` −12.62%, `backlog` −9.97%, `closures` −9.53%, `callbacks` −8.90%, `requests` −8.86%, `offsets` −7.25%, `deduplicate` −6.65%, `collector` −5.89%, `fragments` −5.03%, `telemetry` −2.75%, `reduction` −0.28%).

**Multi-session round-robin (`website/sites/tinyscript/examples/round-robin/native.c`):**

- `rr-100`: `2.73 → 2.56 µs/event` (−6.3%), live heap `235.6 → 231.6 KB` (−40 B/session).
- `rr-100k`: `3.33 → 3.03 µs/event` (−9.0%), live heap `234.3 → 230.3 MB` (−4.0 MB), RSS `247.2 → 243.4 MB`.
- `rr-1m` (1,000,000 live sessions): `3.29 → 3.16 µs/event` (−4.1%), live heap `2,343.9 → 2,303.9 MB` (−40.0 MB), RSS `2,401.2 → 2,357.4 MB` (−43.8 MB).

**Verification:** `tinyscript` `mise run test` (1,117/1,117 CLI cases, 1,674 embedding checks, 616 regexp vectors, 0 lint warnings), `wasm-host:test` (20/20), full ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined`, 0 reports across all 1,117 CLI cases and test binaries), `tinyscript-napi` `mise run test` (109/109 Node, 108/108 Bun, 4 native cross-compilation targets + `wasm32` + Chromium browser smoke), and `mise run check-acronyms`.
