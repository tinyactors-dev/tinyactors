# Time, search and recovery

[Book](../README.md) / Reference · [Replay a failure](../guides/reproduce.md)

## Time

An instant is a nonnegative integer number of milliseconds since the start of the world. A duration is a nonnegative integer millisecond count or an integer followed by `ms`, `s`, `m`, `h` or `d`. A day is 86,400,000 ms. Logical time is independent of local time zones and daylight saving.

In virtual mode Verify starts at zero and advances explicitly. On `advance` it drains current work, visits the earliest known deadline at or before the destination, drains again and repeats. Work includes runnable actors, ready I/O completions, newly published observations and invoked investigators. A pending operation held by the simulated environment is parked outside that drain. An unresolved host promise can prevent idleness. Return from a processor after scheduling a future reply.

The interpreter selects transitions, handles eventless and internal events and orders its own timers. Verify never interleaves choices inside a macrostep. At equal times it orders independently deliverable external inputs by recorded choice, preserving each source's order. It cannot reorder work already handed to a host. A scripted action **after** `await t.advance('14d')` sees work due at that instant already drained. For a strict deadline compare timestamps. For an inclusive deadline close the observation window after settling the boundary, or check at the following tick with a saved deadline.

Inside `parallel` each call to `advance` registers a branch wake-up relative to the current instant. The scheduler first drains all runnable branches, then advances to the earliest requested wake-up or intervening deadline. Time is shared. Two branches waking one and four seconds from the same instant move the world forward four seconds in total. A waiting client with no runnable branch advancing time can exhaust the wall budget. See [overlapping requests](../guides/load.md).

## Bounds

| `limits` key | Default per episode | Counts |
|---|---:|---|
| `steps` | 1,000 | Driver inputs, world mutations, client calls and processor deliveries |
| `choices` | 1,000 | Resolved decisions, including scheduled alternatives |
| `time` | `30d` | Elapsed virtual time |
| `probes` | 100 | Investigator requests |
| `wall` | `60s` | Real elapsed time, including a host that never settles |

Limits end the affected episode as inconclusive, preserving earlier findings. Set an explicit bound for deliberate infinite workloads. Only a new logical episode resets the counters. A world can outlive many episodes. Live monitoring uses real time, admits no replay guarantee and cannot accelerate a remote server.

## Traversal

| Strategy | Selection | Stopping rule |
|---|---|---|
| `sample` | Seeded domain draws, applying weights | Run budget |
| `guided` | Prefer uncovered driver edges, processor outcomes, advertised target edges and monitor activations | Run budget |
| `enumerate` | Explore a tree of finite decisions in declaration order, reconstructing prefixes by replay or checkpoint | No alternatives left or budget reached |
| `replay` | Follow recorded decisions and compare their contexts | End of recording or first disagreement |

A completed enumeration covers choices exposed by the scenario and adapter under the stated bounds. Internal host schedules, values omitted from a domain and alternate implementations are outside that claim. A run hitting its step or time limit leaves a frontier. A nonempty frontier is incomplete even if every visited leaf passed.

An independent run starts with fresh state. A persistent world continues application, driver, environment and monitor state across episodes. Sampling in that world is path dependent. Enumeration always branches from the same starting cut. Guided coverage is a search heuristic. Equal coverage never justifies discarding a world as equivalent.

## Recovery and checkpoints

`restart('restart')` restores the target's normal snapshot and store. `restart('rebuild')` reconstructs from the application's durable business data. The adapter owns those operations and their documented differences. Neither rolls back the observer, so a promise made before recovery remains outstanding.

A verification checkpoint freezes a whole world at a settled cut. It includes the target, pending external effects, clocks, driver memories, live monitor partitions and children, observations awaiting delivery, deduplication cursors, journal position, seeded generator state and version manifest. The manifest names the target build, adapter version, fixture, scenario, chart and generator digests. Raw application snapshots alone cannot restore a verification world.

Resume fails on incompatible manifests. A deliberate upgrade uses the comparison workflow, with an adapter that can migrate that checkpoint. A missing external component, unrecorded side effect or live socket prevents a reproducible fork. Each fork owns an isolated writable copy of all effects.

[Next · Command line](cli.md)
