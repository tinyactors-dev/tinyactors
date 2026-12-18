# Memory

This program measures what an actor, a message and a delayed send cost
on your runtime, part by part: what the core reserves and uses, what the
host allocates beside it, quickjs's heap, and what the process holds. It
prints whole bytes per thing, for both datamodels: `"node"`, whose
variables live in your runtime's own engine, and `"ecmascript"`, the
portable charts on QuickJS. The measured chart is a counter with no
script, so it runs unchanged on either.

```sh
node examples/memory/main.mjs                       # or: bun examples/memory/main.mjs
node examples/memory/main.mjs --counts 1000000
node examples/memory/main.mjs --datamodel ecmascript --quickjs-memory-limit 8589934592   # one of them
node examples/memory/main.mjs --chart my-chart.scxml --data '{"text": "a longer message"}'
```

One run of it at a million of each (2026-12-18; ta-bench on exe.dev: AMD
EPYC 9554P, 2 CPUs, 8 GiB, Linux 6.12.115; node 22.23.5; the code at
`bea8c143`, after `@tinyactors/node` 0.6.1 and core 0.7.0), on the
`"node"` datamodel and on `"ecmascript"` with quickjs's heap at its
default 1 GiB:

```output
node 22.23.5, datamodel node, tracing on, 1000000 of each

                              core reserved  core used  host other  quickjs  accounted  process  blob
per actor, started                    196 B      179 B         0 B               196 B    536 B
per actor, after an event             196 B      179 B         0 B               196 B    684 B
per actor, hibernated                  82 B       81 B         0 B                82 B    118 B 154 B
per message waiting                   114 B      114 B         0 B               114 B    317 B
per delayed send pending              159 B      159 B         0 B               159 B    363 B

core's records: actor 81 B, event 114 B, timer 45 B
```

```output
node 22.23.5, datamodel ecmascript, tracing on, 1000000 of each

                              core reserved  core used  host other  quickjs  accounted  process  blob
per actor, started                    196 B      179 B         0 B    600 B      796 B   1108 B
per actor, after an event     failed: InvalidError: the value could not be made a payload
per actor, hibernated                  82 B       81 B         0 B      0 B       82 B     93 B 184 B
per message waiting                   114 B      114 B         0 B    178 B      292 B    317 B
per delayed send pending              159 B      159 B         0 B    178 B      337 B    366 B

core's records: actor 81 B, event 114 B, timer 45 B
```

The process column by population, from the same run (bytes per thing;
bun 1.4.1 beside node):

| runtime, datamodel, row | 10,000 | 100,000 | 1,000,000 | 2,000,000 |
|---|---|---|---|---|
| node, node, actor, started | 765 B | 719 B | 536 B | 528 B |
| node, node, actor, after an event | 1417 B | 865 B | 684 B | 671 B |
| node, node, actor, hibernated | 651 B | 274 B | 118 B | 100 B |
| node, node, message waiting | 608 B | 399 B | 317 B | 303 B |
| node, node, delayed send pending | 749 B | 493 B | 363 B | 345 B |
| node, ecmascript, actor, started | 1203 B | 1013 B | 1108 B | failed |
| node, ecmascript, actor, after an event | 1909 B | 1624 B | failed | failed |
| node, ecmascript, actor, hibernated | 746 B | 159 B | 93 B | 88 B |
| node, ecmascript, message waiting | 575 B | 344 B | 317 B | 315 B |
| node, ecmascript, delayed send pending | 632 B | 395 B | 366 B | 364 B |
| bun, node, actor, started | 1463 B | 648 B | 630 B | 602 B |
| bun, node, actor, after an event | 1811 B | 892 B | 808 B | 774 B |
| bun, node, actor, hibernated | 1205 B | 222 B | 100 B | 91 B |
| bun, node, message waiting | 1127 B | 476 B | 398 B | 394 B |
| bun, node, delayed send pending | 1654 B | 560 B | 455 B | 445 B |
| bun, ecmascript, actor, started | 1635 B | 1062 B | 1112 B | failed |
| bun, ecmascript, actor, after an event | 1985 B | 1658 B | failed | failed |
| bun, ecmascript, actor, hibernated | 1103 B | 196 B | 97 B | 89 B |
| bun, ecmascript, message waiting | 636 B | 401 B | 325 B | 318 B |
| bun, ecmascript, delayed send pending | 676 B | 439 B | 371 B | 366 B |

The rows marked failed are quickjs's heap, at its default 1 GiB: a
million actors after an event need about 1.2 GB of it, and two million
started actors about 1.2 GB too, so the event at a million and the
spawns at two million were refused (bun's process exited at two
million). 4,000,000 was not run: it does not fit in the machine's 8 GiB. The other
columns are the same on node and bun, and vary by at most a byte
between counts from 100,000 up.

A second run the same day on the same machine raised quickjs's heap to
6 GiB (`--quickjs-memory-limit 6442450944`) for the `"ecmascript"` rows
at a million and two million, and every row fit. The process column of
that run:

| runtime, row | 1,000,000 | 2,000,000 |
|---|---|---|
| node, actor, started | 1108 B | 1106 B |
| node, actor, after an event | 1706 B | 1704 B |
| node, actor, hibernated | 93 B | 87 B |
| node, message waiting | 317 B | 315 B |
| node, delayed send pending | 366 B | 364 B |
| bun, actor, started | 1109 B | 1108 B |
| bun, actor, after an event | 1717 B | 1710 B |
| bun, actor, hibernated | 96 B | 89 B |
| bun, message waiting | 324 B | 318 B |
| bun, delayed send pending | 370 B | 367 B |

Its other columns are the first run's, and an actor after an event
accounts for 1372 B: core 196 B and quickjs 1176 B.

## What the columns mean

Each column but process comes from a count that is exact: the core's
definitions, its own counters, or the bytes an allocator was asked for.

- **core reserved** is the core's region for one more of the thing: what
  a host sized for the count holds beyond one sized for none of it. The
  host holds it from its creation, whether the things exist or not, so
  plan with this number. For an actor it is its record (81 B), the
  instance of the image's largest chart, and its share of the string
  slab (16 B by default).
- **core used** is what the things use of that region, from the core's
  own counters (`host.stats`' pools): the records in use of each pool
  times the record's size, which the last line prints, and the slab of
  instances and strings. A hibernated actor keeps its record and gives
  its instance back; a name it was spawned with stays in the string slab.
- **host other** is what the host allocates beside its regions
  (`allocatedBytes` less `regionBytes` in `host.stats`): nothing per
  thing in a host sized up front.
- **quickjs** is, on `"ecmascript"`, QuickJS's heap and the C library's
  header of 16 B beside each of its blocks (`host.quickjsHeapBytes` and
  `host.quickjsHeapBlocks`). An actor's variables and a message's data
  are here. On `"node"` it is empty: they are in your engine's heap.
  QuickJS allocates by its types and fixed rules, so this column follows
  from a formula: the capacity guide's "Work out what an actor costs",
  which `mise run layout` in tinyactors-core prints and checks.
- **accounted** is core reserved, host other and quickjs together.
- **process** is what the process holds more for each thing, the host
  included: its own pages, not the code of mapped files. It is the
  machine's and the engine's reading, never exact: the gap between it and
  accounted is mostly the JavaScript engine holding the chart's data (on
  the `"node"` datamodel, an actor's variables live in your engine's heap,
  which no column above sees), then malloc's overhead per block and the
  fixed costs of a host and an engine spread over the count.
- **blob** is what a hibernated actor leaves in your store.

The binding's own tables and arenas (its session rows, for one) are not a
column: the package has no API for them. Its tests count them. Nor is
the `"ecmascript"` datamodel's own table of sessions and values, beside
QuickJS's heap: 160 B a session and 24 B a value, in the capacity guide.

## What the rows mean

- **per actor, started:** an actor that ran its first step and waits.
- **per actor, after an event:** the same actor after it handled one
  event. It keeps that event as `_event` until the next one.
- **per actor, hibernated:** an actor in a population that keeps at most
  1000 actors in memory and the rest in a store, measured once the last
  1000 are hibernated too. It uses 81 B of records (the reservation is
  81 B to 83 B, its share of the region's indexes included), and
  its blob is in the store; its instance went back to the slab, and a
  name it was spawned with would stay in the string slab (the default
  config reserves 16 B of strings per actor).
- **per message waiting:** an event in an actor's mailbox, before the
  actor handles it.
- **per delayed send pending:** a `<send delay>` that has not fallen due.
  It holds its message until then.

A row that fails prints what stopped it. At its default 1 GiB, quickjs's
heap does not hold a million resident actors after an event:
`--quickjs-memory-limit` raises it.

## Options

| Option | Default | What it changes |
|---|---|---|
| `--counts N,N,...` | 100000 | how many of each it makes, one table per count |
| `--datamodel node,ecmascript` | both | the datamodels, each in turn |
| `--no-tracing` | tracing on | the host's `tracing` |
| `--chart file.scxml` | a counter | the chart of the actors it measures |
| `--data JSON` | `{"text": "hello"}` | the data of each message and delayed send |
| `--quickjs-memory-limit BYTES` | 1 GiB | quickjs's heap limit (`quickjs.memoryLimit`) |
| `--csv file.csv` | none | appends every row to the file, for a chart |

## How it measures

Each row runs in a process of its own. It sizes every pool the row fills
for the count up front, so no pool grows during the measurement. Core
reserved is the difference between the regions of two hosts, one sized
for the count and one for none of it. The rest it reads before and after
making the things: `host.stats`, quickjs's heap and, after a collection,
the process's memory, which counts from before the host is made. The
record sizes come from two more hosts per pool, at 2^16 and 2^17 of it,
as the core checks its own (`tools/layout/layout.c` in
`tinyactors-core`); the example's test checks each core column against
that program, `ta-layout`, which `mise run build` builds beside the
addon.

On Linux, the process's memory is the process's anonymous pages, in memory or swapped
out (`RssAnon` and `VmSwap` in `/proc/self/status`): what the host, the
engine and quickjs allocate. It leaves out the pages of mapped files,
the code of the runtime and the addon, which the kernel drops when the
machine runs short of memory and reads back when they run again: they
are no cost per thing, and dropped between the two samples they made a
row negative. Elsewhere it is the resident set (`process.memoryUsage().rss`).

The host and the engine have fixed costs, which a small count shows
more in the process column. The other columns do not vary between runs.

## The data

[`results/2026-12-18.csv`](results/2026-12-18.csv) holds the run the
tables above come from: node and bun, each datamodel, at 10,000,
100,000, 1,000,000 and 2,000,000 of each thing, on one machine with
nothing else running (2026-12-18; ta-bench on exe.dev: AMD EPYC 9554P,
2 CPUs, 8 GiB, Linux 6.12.115; node 22.23.5, bun 1.4.1; the code at
`bea8c143`, after `@tinyactors/node` 0.6.1 and core 0.7.0). It came from:

```sh
for runtime in node bun; do
  $runtime examples/memory/main.mjs --counts 10000,100000,1000000,2000000 \
    --csv examples/memory/results/2026-12-18.csv
done
```

[`results/2026-12-18-quickjs-6gib.csv`](results/2026-12-18-quickjs-6gib.csv)
holds the second run, with quickjs's heap at 6 GiB, on the same machine:

```sh
for runtime in node bun; do
  $runtime examples/memory/main.mjs --datamodel ecmascript \
    --counts 1000000,2000000 --quickjs-memory-limit 6442450944 \
    --csv examples/memory/results/2026-12-18-quickjs-6gib.csv
done
```

Each line is one row at one count: `runtime`, `datamodel`, `tracing`,
`count`, `row`, `core_reserved`, `core_used`, `host_other`, `quickjs`,
`accounted`, `process`, `blob` (bytes), `failed` (what stopped a row
that failed), `machine` and `date`. Plot `process` against `count` for
each `row` to see the fixed costs spread.

[`results/2026-12-04.csv`](results/2026-12-04.csv) and
[`results/2026-12-04-quickjs-6gib.csv`](results/2026-12-04-quickjs-6gib.csv)
are the same runs on the same machine at `babcde60`, the code of
`@tinyactors/node` 0.5.0 and core 0.6.0, when a message took 106 B of
the core's region.
[`results/2026-11-25.csv`](results/2026-11-25.csv) is an earlier run, on
another machine (Intel Xeon @ 2.10GHz, 4 CPUs, 16 GiB) with quickjs's
heap at 8 GiB and counts up to 4,000,000; it names the datamodels by
their names then, `native` for `"node"` and `quickjs` for
`"ecmascript"`.
[`results/2026-11-20.csv`](results/2026-11-20.csv) is an earlier run of
the program before it accounted each part: its columns are `memory` (the
whole resident set, which also counted the runtime's code paged in),
`heap`, `core_reserves` and `blob`.

A new run goes into a new file under `results/`, named by its date; the
earlier files stay. The root `AGENTS.md` ("Published numbers") says when
to run it again and which documents quote it.

[Capacity and memory](../../docs/guide/capacity.md) says how to size a
host. `mise run layout` in `tinyactors-core` lists the core's records.
