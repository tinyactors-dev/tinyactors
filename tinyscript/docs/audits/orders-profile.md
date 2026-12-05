# orders.js: where Tinyscript's instructions go, and a plan to beat QuickJS-ng

The execution-profile program `bench/profiles/orders.js` (bench/profiles/README.md) runs 23 to 53
times slower on Tinyscript than on QuickJS-ng. This audit measures where the instructions go,
attributes the gap to causes with experiments, and ranks what to change. Goal: g-instructions,
fewer instructions than QuickJS-ng on every workload, with g-memory holding.

Measured on main at a5e9ad93e (the stock build) and ef218dee7 (the experiments' private copy),
2026-12-05, in a cloud container with 4 CPUs, clang 22,
QuickJS-ng from tinyactors-core/third_party, callgrind 3.22. The scripts, variants and callgrind
files lived in the session's scratch directory and are described below, so they can be made again.

## The numbers

Wall time, median of five runs (`build/<dir>/benchmark/profiles`, as `mise run bench:report` runs it):

| Profile | Tinyscript | QuickJS-ng | Ratio |
|---|---:|---:|---:|
| once | 99.3 ms | 1.87 ms | 53x |
| repeated | 1,797 ms | 53.1 ms | 34x |
| sessions | 2,866 ms | 125.6 ms | 23x |

Instructions (callgrind, one run of each profile, load included):

| Profile | Tinyscript | QuickJS-ng | Ratio |
|---|---:|---:|---:|
| once | 710 M | 18.8 M | 38x |
| repeated | 12,956 M | 609 M | 21x |
| sessions | 20,544 M | 1,083 M | 19x |

The 42x is the once profile (53x in wall time here, 38x in instructions): it is the load. The
repeated and sessions profiles, where a host spends its time, are about 20x in instructions.

## Where the instructions go

| Bucket (inclusive Ir) | once | repeated | sessions |
|---|---:|---:|---:|
| Compile the program (`ta_tinyscript_compile`) | 312 M (44 %) | 312 M (2 %) | 312 M (2 %) |
| Prepare (`ta_tinyscript_prepare`) | 14 M | 14 M | 14 M |
| `new Function` compiles (`ta_compile_source`, 4 per load) | 95 M (13 %) | 95 M (1 %) | 97 M (0.5 %) |
| Collection (`ta_collect_paused`) | 140 M (20 %) | 5,187 M (40 %) | 6,658 M (32 %) |
| of which packing a session at park (`ta_park`) | 0 | 0 | 1,258 M (6 %) |
| Interpretation and natives (the rest of `ta_tinyscript_run`) | ~150 M | ~7,300 M | ~11,000 M |

### By feature (repeated profile, a variant of orders.js with one feature taken out)

| Variant | Tinyscript | QuickJS-ng | Tinyscript saved | QuickJS-ng saved |
|---|---:|---:|---:|---:|
| orders.js | 12,956 M | 608 M | | |
| no async settlement (`settle` applies its two steps synchronously) | 2,605 M | 399 M | 10,351 M | 210 M |
| no JSON round trip in `main` | 11,933 M | 478 M | 1,023 M | 131 M |
| no Proxy (the ledger is the plain object) | 12,361 M | 596 M | 595 M | 12 M |
| no `new Function` (plain functions) | 12,752 M | 609 M | 204 M | 0 |
| no generator (`eventSequence` fills an array) | 13,089 M | 609 M | −133 M | −1 M |

The gap on repeated is 12.35 G instructions; the async settlement path is 10.35 G of it (84 %).
Taking a feature out also shrinks the live set the collector traces, so the savings overlap: the
JSON round trip costs the same on both engines in isolation (below), and its 1 G in the program is
mostly collections.

### Feature costs in isolation (per operation, once profile, (Ir at 200 − Ir at 0) / 200)

| Operation | Tinyscript | QuickJS-ng | Ratio |
|---|---:|---:|---:|
| `new Promise(r => r(i)).then(cb)`, job run | 613 K | 15 K | 41x |
| `async function` with one `await` | 473 K | 12 K | 39x |
| `await Promise.race([a, b])` in an async function | 2,578 K | 44 K | 59x |
| `for await` over an async generator of two values | 2,892 K | 54 K | 53x |
| orders.js's whole `settle()` | 4,783 K | 107 K | 45x |
| `JSON.stringify` + `JSON.parse` of an event | 36 K | 37 K | 1.0x |
| the three RegExps of an event | 107 K | 29 K | 3.7x |
| Proxy `set`, `has`, `get`, `deleteProperty` through `Reflect` | 71 K | 10 K | 7.3x |
| `Reflect.apply` of a `new Function` result (compile amortized over 200) | 151 K | 7.8 K | 19x |

The micro costs include the collections the 200 pending operations cause: in `promise-200`,
82 M of the 123 M run (67 %) is collection.

## Attribution: the causes, largest first

### 1. The collector collects after allocating a quarter of the live set (34 % of the repeated gap)

`ta_collect_place` (src/realm.c:2014, 2019) sizes a resized heap to live + max(live/2, 512) and sets
`collect_below` to max(live/4, 512): the next collection comes once live/4 more bytes are
allocated. Each collection is a full trace and compaction of the live set. When the live set grows
(orders.js leaves 50 settlements pending until `main` returns, and their promises stay live),
every quarter-step traces everything again:

- once: 146 collections in one `main(1)`; the live set grows from 6 to 2,918 objects (222 KB).
- repeated: 3,325 collections, about 1.56 M instructions each, 5.19 G in all (40 %).
- `promise-200` (200 pending promises): 121 collections for a live set of 2,800 objects.

Experiment (on top of cause 3's fix, so the live set is the smaller one): with the next
collection at a gap of 512 B and a resized heap of 2 x live (`least = TA_HEAP_MINIMUM_FREE`,
`spare = live`), repeated goes from 11.98 G to 7.82 G (−4.17 G, −35 %), once from 698 M to
623 M, and sessions to 15.31 G (with cause 3: −5.23 G from 20.54 G). Results are unchanged.

### 2. Promises and async generators are guest library code, heavy in objects and steps (most of the rest of the async gap)

Promises, async functions and async generators run in the guest library bodies `promiseJob`
(spec/tinyscript.xml:1729) and `asyncGeneratorJob` (spec/tinyscript.xml:1983), which the compiler
links into every program that names Promise or async (src/binding.c:1305 `ta_link_promise`). A
promise's state is a guest array grown with `Object.defineProperty`, each reaction a record array,
each resolving pair two closures and a `done` array. One pending `new Promise(...).then(cb)` keeps
about 14 objects and 850 B live; QuickJS-ng keeps a promise and a reaction record. Every operation
runs hundreds of interpreted steps (`promise-200`: 1,665 steps per promise, then, and job), mostly
in step mode (`ta_step`; `ta_run_blocks`, the block mode, is under 2 % of the run). The micro
costs above are 39x to 59x QuickJS-ng's; with the collector's part taken out, a promise with
`then` still costs about 145 K instructions to QuickJS-ng's 15 K.

### 3. The promise driver makes its helpers again on every call (8 % of the repeated gap)

`promiseJob`'s body declares ten helpers (`intrinsic`, `append`, `settle`, `resolveWith`,
`resolving`, `capability`, `species`, `perform`, `coerce`, `requireObject`) as arrow functions
inside the function, so every Promise operation allocates them again, and the resolving functions
a promise keeps hold that environment live. `asyncGeneratorJob` does the same with nine helpers
(some of them capture the generator's state legitimately). Experiment: the ten helpers as
module-level functions of the library module (`ta_promise_header` and the body, nothing else):
repeated 12.96 G to 11.98 G (−0.98 G, −7.5 %); `promise-200` live set 2,800 to 1,950 objects;
tests/promises.js, async.js, async-checkout.js, promise-iterables.js, for-await.js and
async-generators.js print the same.

### 4. Every compile parses and lowers the guest library bodies from source (45 % of the once gap)

Compiling orders.js costs 312 M instructions; a one-line program costs 0.44 M. The difference is
the library bodies the program reaches, linked as source text and parsed, inventoried and lowered
in every compile: `ta_parse_source` 197 M (the promise and async-generator drivers through
`ta_link_library`, src/binding.c:1276, and the visitors), `ta_build_dispatch` 100 M
(src/protocol.c:439), `ta_inventory` 93 M, `ta_build_visitors` 17 M. Each `new Function` compile
costs about 20 M for the same reason (`ta_compile_linked`, src/compiler.c:755, 21,480 shift
expressions parsed in 20 compiles): 95 M per load, 13 % of once. QuickJS-ng's whole once run,
its compile included, is 18.8 M.

### 5. A session packs its heap at every park (sessions: 6 % of the gap)

`ta_pack_parked` (src/realm.c:282) collects a parked session whose gap is above
max(held/4, 256) B, to give memory back while it rests (d-heap-sizing-small). In the sessions
profile, every event switches sessions, so 9,901 parks each pay a collection: 1.26 G, about
127 K instructions per event, more than QuickJS-ng's whole cost per event (108 K). Experiment:
with no pack at park, sessions goes from 15.31 G to 14.47 G (−0.84 G) on top of causes 1 and 3.

### 6. Proxy traps, RegExp and calls through Reflect.apply (about 6 % together)

In isolation, a Proxy operation through its trap and `Reflect` is 7.3x QuickJS-ng, the three
RegExps 3.7x, and a call through `Reflect.apply` about 6x once the compile is amortized. In the
program, Proxy is 0.6 G of the repeated gap.

### What remains

After causes 1 and 3 (exp2), repeated is 7.82 G against 0.61 G (12.8x): interpretation is
5.7 G of it (`ta_step` 2.28 G exclusive, `ta_executor_run` 1.64 G, property access plans 0.35 G,
`ta_map_get` 0.12 G), and the async path is still most of it (the no-async variant runs in 2.6 G
before any fix). Sessions after causes 1, 3 and 5 is 14.47 G against 1.08 G.

## Plan of attack

Savings are in instructions, on the profile named, measured where it says "measured" and
estimated otherwise.

### Quick wins (hours)

| # | Change | Where | Saving | Cost per instance | Risk | Packet |
|---|---|---|---|---|---|---|
| Q1 | Hoist `promiseJob`'s ten helpers to module-level functions of the library module; the same for `asyncGeneratorJob`'s helpers that capture no generator state | spec/tinyscript.xml:1729 and 1983 (with `spec:update`), src/binding.c:1265 `ta_promise_header` | measured −0.98 G (−7.5 %) on repeated; fewer live objects per pending promise (14 to 10) | none: fewer objects per promise | low: the same code, at module scope; the Promise and AsyncGenerator slices of test262 must not move | the owner of the promise driver (p2-async's follow-up), or a small new packet |
| Q2 | Let a running heap grow to 2 x live before it collects: `least = TA_HEAP_MINIMUM_FREE`, `spare = live` | src/realm.c:2014, 2019 | measured −4.17 G (−35 %) on repeated, −75 M once; sessions −5.2 G with Q1 | a running session's heap peaks at 2 x live instead of 1.5 x; a parked session is packed as before | medium: amends d-heap-sizing-small's numbers; the memory gate and the 10,000-session counts must be measured again | the coordinator's decision (amends d-heap-sizing-small), then a small packet |
| Q3 | Pack a parked session only when it is cold: not at every park, but when it has not run for N parks, or when the executor's memory passes a bound | src/realm.c:282 `ta_pack_parked` | upper bound measured −0.84 G (−6 %) on sessions | idle sessions as today; hot sessions keep their gap until they cool | medium: g-memory at 10,000 sessions depends on the bound chosen | the same decision as Q2 |

Q1 is the only one that changes no decision. Q2 and Q3 trade memory for instructions and amend
d-heap-sizing-small, so they wait for the coordinator. None was landed with this audit.

### Structural work

| # | Change | Where | Expected saving | Cost per instance | Risk | Packet |
|---|---|---|---|---|---|---|
| S1 | Promises, reactions and resolving functions as native records (state, value, reaction list; a resolving function as a native function kind with internal slots), and the async function and async generator drivers in C, so an await or a resolve does not run the guest driver | src/promise.c, the promise natives, spec's `promiseJob` and `asyncGeneratorJob` | most of the async path: the no-async variant is 2.6 G of repeated's 12.96 G; a promise with `then` from ~145 K (collector aside) toward QuickJS-ng's 15 K | lower: about 3 objects per pending promise instead of 10 to 14 | high: semantics of thenables, species, ordering of jobs (test262's Promise and async slices, tests/promises.js's V8 order) | new packet, "native promises"; it supersedes Q1 |
| S2 | A young collection during runs: trace only what was allocated since the last collection, as the park path already does with a pinned block (`ta_collect_young`, src/realm.c:1923), so a growing live set is not traced again each time | src/realm.c, src/heap.c | most of the remaining 0.57 G of collection on repeated after Q2, and the collections a long-lived live set causes | a remembered set or a write barrier: per store, not per object | high: a write barrier touches every store the interpreter makes | new packet; measure after Q2 and S1 |
| S3 | Library bodies lowered ahead of time: the promise and async-generator drivers, the dispatch drivers and the visitors parsed and lowered once, when Tinyscript is built, into a form the compiler links (lowered IR or emitted functions with relocations), so a compile only lowers the program's own text | src/binding.c:1276 `ta_link_library`, src/protocol.c:439 `ta_build_dispatch`, `ta_build_visitors`, the Makefile's generated files | once: compile from 312 M to the program's own cost (estimate 20 M); each `new Function` from 20 M to under 1 M | none per instance; the compiler binary grows by the lowered bodies | medium: the library's lowering must not depend on the program (it is shared today because it is text) | new packet under d-ahead-of-time |
| S4 | Keep library and async code in block mode: find which instructions of the promise driver, the generators and the property-access paths fall back to `ta_step`, and lower them for blocks | src/interpreter.c (`ta_step`, `ta_run_blocks`), src/property.c `ta_property_access_plan` | part of the 5.7 G of interpretation left on repeated after Q1 and Q2 | none | medium | the interpreter's packet (d-executor-cost applies) |
| S5 | Proxy traps called without the generic call path, and `Reflect.apply` of a linked function without the cold bridge for a call with an array literal | src/proxy.c, src/linked.c | 0.6 G on repeated, and 6x to 7x on the micro costs | none | low to medium | the Proxy and linked-images packets |

### Order

1. Q1 now: no decision, measured, and it shrinks every later measurement.
2. Q2 and Q3 after the coordinator's decision on d-heap-sizing-small, with the memory gate run
   again.
3. S1: with Q1 and Q2, the async path is most of what is left on every profile.
4. S3: the once profile and every `new Function`; independent of the others.
5. S2, S4 and S5, measured again after S1.

Q1 and Q2 together bring repeated from 21x to 12.8x QuickJS-ng's instructions. Beating QuickJS-ng
on repeated and sessions needs S1. Beating it on once needs S3, since its whole run is 18.8 M.

## How to measure again

- Build `build/<dir>/benchmark/profiles` as `mise run bench:report` does, write the events with
  `node events.mjs` in bench/profiles, and run `profiles bench/profiles/orders.js EVENTS
  tinyscript|quickjs once|repeated|sessions`.
- For callgrind, compile bench/profiles.c with `MEASUREMENTS = 1` and run it under
  `valgrind --tool=callgrind`; `callgrind_annotate --threshold=100 --inclusive=yes` gives the buckets
  above (`ta_tinyscript_compile`, `ta_compile_source`, `ta_collect_paused`, `ta_park`,
  `ta_tinyscript_run`).
- The feature variants change one function of orders.js each, as the table says; the micro
  programs export `main(seed)` and `summary()` and loop over one operation 0 and 200 times.
- A collection's live set: a gdb breakpoint on `ta_collect_place` that prints `trace->count` and
  `trace->live_bytes`.
