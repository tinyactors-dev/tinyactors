# The scaling gate

`mise run scale` asks one question: does any host operation do work that
grows with the number of actors? A host of a million actors must take a
send, a spawn or a wake for what it costs at a thousand.

It answers with instructions, not time. `ta-scale` (`scale.c`) makes a
host of N actors of an order chart on the null datamodel (core's work
alone, no engine), each with a delayed send pending, and runs each
operation 256 times on actors drawn from a seeded generator, inside one
call of `scale_measured`. callgrind counts only inside that call and
dumps each operation's count; the task divides by the calls. The same
build gives the same counts on every run and every machine of an
architecture, so the gate needs no samples, no quiet machine and no
allowance for noise.

| Measured | How |
|---|---|
| instructions per call | spawn, an event to a resident actor and to any actor, `send_many`, a delayed send armed, a lookup by name, `locate`, a page of `sweep`, `hibernate`, `wake`, `terminate` |
| bytes per actor | what the host held through its allocator once the population was made, divided by N |
| events a second (`--throughput`) | natively, one event to each of 256 actors at a time, for a second: a report for the benchmark machine, never gated |

Each runs in two scenarios: **resident** (every actor in memory) and
**hibernated** (all but 1024 hibernated, their blobs kept by the program
and woken when the host asks), at populations eight times apart: 2,048,
16,384 and 131,072, and with `--full` 1,048,576 too. An operation whose
count, or the bytes per actor, grows more than ×1.35 from one population
to the next fails the task: work proportional to the population grows ×8
there, a logarithm far less. The region is sized for the population up
front, so the hibernated scenario's bytes per actor are the resident
one's; the blobs are the application's.

The task prints a table per scenario and writes the numbers, the machine
and valgrind's version to `build/scale/scale.json`. `mise run test` runs
the fast populations, `mise run test --full` all of them. valgrind is
pinned for Linux only (the root `mise.toml`); on macOS the test task says
so and goes on.

## Results

`results/<date>.json` holds a full run on the benchmark machine (`ta-bench`,
2 CPUs, 8 GB), with `--throughput`. On 2026-12-04 (AMD EPYC 9554P, valgrind
3.28.0), from 2,048 to 1,048,576 actors, every operation stayed within
x1.25 of its instructions and memory settled at 747 B an actor. Events a
second stayed flat with a resident set of 1024 (about 2.6 million), but
with every actor resident they fell from 2.65 million to 0.77 million at
the same instructions: an event to an actor drawn at random from a
population of 750 MB misses the CPU's caches. That is the limit a resident
population meets, and what hibernating the idle ones avoids.
