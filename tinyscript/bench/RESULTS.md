# Callgrind comparison

Each engine compiles the same checked-in JavaScript and prepares the entry
point before collection starts. Callgrind counts retired machine instructions
(`Ir`) inside the invocation wrapper. The harness requires identical output
for each pair. The two comparison binaries link the same Tinyscript library.

Measured on 4 December 2026 on an AMD EPYC 9V74, x86-64 Linux, GCC 14.2.0
at `-O2`, Callgrind 3.24.0. Upstream QuickJS is Bellard’s 2026-06-04
release at `3d5e064e9dd67c70f7962836505a7fa067bf0a4e`, compiled with
its required `-fwrapv`. QuickJS-ng is the vendored 0.17.0.

| Workload | Tinyscript | Upstream QuickJS | QuickJS-ng | Fewer instructions than upstream |
| --- | ---: | ---: | ---: | ---: |
| Numeric loop | 65,100,843 | 83,279,226 | 155,584,112 | 21.8% |
| Numeric loop with a helper | 65,100,861 | 156,179,616 | 236,884,502 | 58.3% |
| Branching reconnect policy | 206,451,121 | 328,454,104 | 576,553,938 | 37.1% |
| Clamp a retry deadline with Math.min/max | 28,398,946 | 95,503,891 | 155,639,725 | 70.3% |
| Resume a generator 10,000 times and cancel through a yielding finalizer | 6,461,238 | 20,180,006 | 24,810,932 | 68.0% |
| Append status lines and branch from a saved header | 2,019,397 | 2,601,207 | 3,445,453 | 22.4% |
| Deduplicate message IDs within each batch | 32,593,949 | 35,740,038 | 93,969,290 | 8.8% |
| Track the last offset for each of 64 partitions | 9,131,174 | 13,125,404 | 39,035,131 | 30.4% |
| Maintain a rolling total in a 16-sample latency buffer | 6,789,987 | 8,699,925 | 15,294,250 | 22.0% |
| Sum pending counts across live partition records | 5,744,321 | 8,454,660 | 11,364,454 | 32.1% |
| Read inherited and overridden session retry delays | 7,286,519 | 7,929,299 | 13,001,214 | 8.1% |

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

These counts describe warm invocation on these workloads. Startup, general
JavaScript objects, collection pauses and SCXML workloads remain unmeasured.
