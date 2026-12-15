# Callgrind comparison

Each engine compiles the same checked-in JavaScript and prepares the entry
point before collection starts. Callgrind counts retired machine instructions
(`Ir`) inside the invocation wrapper. The harness requires identical output
for each pair. The two comparison binaries link the same Tinyscript library.

Measured on 4 December 2026 on an AMD EPYC 9V74, x86-64 Linux, GCC 14.2.0
at `-O2`, Callgrind 3.24.0. Upstream QuickJS is Bellard’s 2026-06-04
release at `3d5e064e9dd67c70f7962836505a7fa067bf0a4e`, compiled with
its required `-fwrapv`. QuickJS-ng is the vendored 0.17.0.

At commit `18ad163d`, Tinyscript used fewer instructions than upstream QuickJS on 17 of 18 workloads.

| Workload | Tinyscript | Upstream QuickJS | QuickJS-ng | Change vs. upstream |
| --- | ---: | ---: | ---: | ---: |
| Numeric loop | 72,903,466 | 83,279,226 | 155,584,112 | 12.5% fewer |
| Rolling 32-bit checksum with Math.imul | 5,115,953 | 6,721,892 | 11,917,449 | 23.9% fewer |
| Numeric loop with a helper | 72,903,486 | 156,179,616 | 236,884,502 | 53.3% fewer |
| Branching reconnect policy | 221,553,748 | 328,454,104 | 576,553,938 | 32.5% fewer |
| Clamp a retry deadline with Math.min/max | 31,802,378 | 95,503,891 | 155,639,727 | 66.7% fewer |
| Resume a generator 10,000 times and cancel through a yielding finalizer | 8,774,019 | 20,179,998 | 24,810,932 | 56.5% fewer |
| Append status lines and branch from a saved header | 2,101,759 | 2,601,207 | 3,445,453 | 19.2% fewer |
| Deduplicate message IDs within each batch | 31,287,525 | 35,740,038 | 93,969,313 | 12.5% fewer |
| Track the last offset for each of 64 partitions | 11,287,264 | 13,125,404 | 39,035,133 | 14.0% fewer |
| Maintain a rolling total in a 16-sample latency buffer | 6,706,295 | 8,699,925 | 15,294,250 | 22.9% fewer |
| Sum pending counts across live partition records | 6,013,928 | 8,454,660 | 11,364,454 | 28.9% fewer |
| Read inherited and overridden session retry delays | 7,040,945 | 7,929,299 | 13,001,222 | 11.2% fewer |
| Select a delivery policy for each event | 4,991,776 | 9,702,991 | 14,758,176 | 48.6% fewer |
| Advance a captured high-water mark per delivered offset | 7,274,196 | 10,630,073 | 15,740,653 | 31.6% fewer |
| Fold delivered byte counts across telemetry batches | 4,079,393 | 4,074,794 | 4,068,815 | 0.1% more |
| Keep the latest cyclic request receipt per partition | 27,701,751 | 31,491,346 | 44,157,837 | 12.0% fewer |
| Decode telemetry frames and recover from invalid JSON | 1,280,985 | 2,447,149 | 2,153,778 | 47.7% fewer |
| Dispatch decoded telemetry event tags | 44,218,969 | 105,763,163 | 196,323,913 | 58.2% fewer |

## Reproduce

From the repository root, with SXML and Valgrind on PATH:

```sh
git clone https://github.com/bellard/quickjs.git /tmp/tinyscript-quickjs
git -C /tmp/tinyscript-quickjs checkout 3d5e064e9dd67c70f7962836505a7fa067bf0a4e
make -C tinyscript -j8 callgrind-upstream UPSTREAM_QUICKJS=/tmp/tinyscript-quickjs
make -C tinyscript -j8 callgrind
```

The upstream target saves profiles and checksums under
`build/benchmark/upstream/callgrind/`. The QuickJS-ng target writes to
`build/benchmark/callgrind/`. Within each directory, each engine and workload
has its own result, Callgrind profile and log.

## What changed

Before register blocks, Tinyscript retired 150,900,935 instructions on the
numeric loop and 529,651,134 on reconnect. Both exceeded upstream QuickJS.
Image preparation now assigns registers to constants and expression
temporaries and groups adjacent assignments and branches. A loop carries
values straight into the next assignment. Its operand locations and branch
destinations are resolved once per prepared module. When a fuel slice ends
inside a block, execution resumes from the original WASM instructions.

The numeric loops both return 89,999,550,000,500,000, reconnect returns
2,450,000, and the deadline clamp returns 29,500,500. The generator checksum
is 50,035,066. Its driver includes the final yield and terminal return, caches
QuickJS iterator methods and property atoms, and uses each engine’s public C
API. The fragments workload appends 2,048 status lines and retains the header
after line 32. Appending to the saved header preserves the full report. Its
length checksum is 12,675. The offsets workload sees the same offset twice
for each partition and accepts 6,400 deliveries. On its initial hash-table
implementation, Tinyscript executed 15,968,248 instructions. Consecutive
numeric keys now index the value array directly. When a key breaks that
ordering, the runtime builds the ordered hash table from the existing entries.
For strict equality with a known Number, the compiler uses the fact that all
non-number tags have NaN bit patterns and emits a WASM floating comparison.

The rolling latency buffer returns 568 after 8,000 samples. The initial
stack interpreter used 17,437,362 instructions. The loader now prepares
numeric array access and tagged value operations directly on registers.
A sparse write or nonnumeric conversion resumes at the original expression
with its operands intact. A numeric literal on the right of `??` needs no
conditional block because evaluating it has no side effects.

The live partition dashboard samples all 64 Map values after each of 200
updates and returns 999,424. Explicit iterator calls produce fresh result
objects. An internal loop can read the value and exhaustion marker in one
operation. The original two-call loop used 9,838,226 instructions.

The delivery callback benchmark returns 50,445,000. Its first implementation
ran 23,730,457 instructions. An immutable local choosing between two named
policies can call their ordinary numeric entries. When two pure conditional
arms perform the same arithmetic on different inputs, the prepared operation
selects the input and performs the arithmetic once. Calls with unknown targets
still use a WASM function table. The callback benchmark measures the known
two-target case.

The closure workload acknowledges 10,000 offsets, including late arrivals,
and returns 49,992,500. Calling the closure through its table entry and
reading its captured cell for every delivery took 34,324,100 instructions.
For a private numeric closure, the compiler now places its captured state in
the calling frame and inlines the body. The factory arguments still evaluate
once. A callback that escapes or receives an argument of unknown type uses
the ordinary environment and function table.

The telemetry workload folds 8,192 frame lengths across 64 batches and returns
356,943. Its ordinary callback path took 21,120,950 instructions. When the
compiler can establish the reducer has no effects and takes numeric inputs,
the traversal folds a contiguous span in its own WASM frame. A span covers
up to 64 values. Holes, nonnumeric inputs and effects keep their ordinary
callback behavior.

The request workload processes 8,000 receipts and retains the latest one
in each of 16 partitions. The receipt and request hold references to each
other. The checksum is 31,876,120. This exercises cycle collection inside
the normal 512 KiB invocation workspace. The original implementation allocated
a hash table for each small record and used 76,509,579 instructions. Two inline
properties cover both record shapes. Interning literal field names also lets
chained reads use the same key across objects.

These counts describe warm invocation on these workloads. Startup, cold compilation,
collection pause times and SCXML workloads remain unmeasured.


## Retained session records

On the same x86-64 build, the embedding API retained the result of
`sessions(count)` from [record-layouts.js](../tests/record-layouts.js) in one
realm slot and collected the heap. Each session has four own fields. Values
below are `ta_tinyscript_collection.after_bytes`, including the result array.

| Live records | Before shared layouts (0a78d47c) | With shared layouts (df7c6a3f) |
| ---: | ---: | ---: |
| 128 | 80,584 B | 19,704 B |
| 256 | 160,456 B | 38,136 B |

The second batch of 128 records added 144 bytes per record to the retained
heap, compared with 624 bytes per record before sharing layouts. This measures
guest heap occupancy for this fixture. Process RSS also includes the runtime,
prepared module and embedder workspaces.

The 18-field connection record in the same fixture also retains a nested owner
object. At 128 connections the original six-slot implementation (3185a939)
retained 282,576 B. Shared layouts with an overflow vector retained 60,512 B.
At 256 connections the figures were 564,176 B and 112,736 B.

## TypeScript layout hints

[entry.ts](types/entry.ts) and [any.ts](types/any.ts) perform 10,000 compound
assignments on the same three-field record. They differ only in the parameter
type. At bbc9b820 the generic constraint saved 9,760,000 instructions inside
`ta_tinyscript_run` (22,928,336 vs 32,688,336). Both programs returned
10,000. To repeat the measurement from the tinyscript directory:

```sh
for sample in entry any; do
    build/tinyscript build --no-link --target wasm --out /tmp/ts-layout/ "bench/types/$sample.ts"
    valgrind --tool=callgrind --collect-atstart=no --toggle-collect=ta_tinyscript_run \
        --callgrind-out-file="/tmp/ts-layout/$sample.cg" build/tinyscript "/tmp/ts-layout/$sample.wasm"
done
grep '^summary:' /tmp/ts-layout/*.cg
```

## Named record literal construction

The compiler emits one construction call for an eligible literal and shares its
ordered property layout across all instances of the module. Both binaries ran
the same source files, compiling their own WASM images. Callgrind collected
instructions inside `ta_tinyscript_run` with release compiler settings.

| Workload | Before (426a7702) | With literal descriptors | Change | Result |
| --- | ---: | ---: | ---: | ---: |
| [Three fields and one read, 8,000 iterations](types/literal-layout.ts) | 36,441,643 | 23,001,266 | −36.9% | 32,004,000 |
| [Cyclic request and receipt, 8,000 events](requests.js) | 38,631,246 | 37,769,498 | −2.2% | 31,876,120 |

From the tinyscript directory, point `runner` at each revision's release
binary and run the same fixtures.

```sh
for source in bench/types/literal-layout.ts bench/requests.js; do
    name=$(basename "$source")
    image="/tmp/${name%.*}.wasm"
    "$runner" compile --out "$image" "$source"
    valgrind --tool=callgrind --collect-atstart=no --toggle-collect=ta_tinyscript_run \
        --callgrind-out-file="/tmp/$name.cg" "$runner" run "$image"
    grep '^summary:' "/tmp/$name.cg"
done
```
