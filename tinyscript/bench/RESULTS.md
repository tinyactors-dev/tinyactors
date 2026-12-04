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
| Numeric loop | 61,800,797 | 83,279,226 | 155,584,112 | 25.8% |
| Numeric loop with a helper | 61,800,815 | 156,179,616 | 236,884,502 | 60.4% |
| Branching reconnect policy | 194,501,067 | 328,454,104 | 576,553,938 | 40.8% |
| Clamp a retry deadline with Math.min/max | 26,400,905 | 95,503,900 | 155,639,761 | 72.4% |
| Resume a generator 10,000 times and cancel through a yielding finalizer | 6,191,171 | 20,179,998 | 24,810,948 | 69.3% |
| Append status lines and branch from a saved header | 1,904,538 | 2,601,207 | 3,445,453 | 26.8% |
| Deduplicate message IDs within each batch | 30,830,210 | 35,740,038 | 93,969,300 | 13.7% |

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
length checksum is 12,675.

These counts describe warm invocation on these workloads. Startup, general
JavaScript objects, collection pauses and SCXML workloads remain unmeasured.
