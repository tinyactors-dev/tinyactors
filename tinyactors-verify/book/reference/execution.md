# Time, search and recovery

[Book](../README.md) / Reference · [Replay a failure](../guides/reproduce.md)

Two clocks matter in a test. **Virtual time** is what the application thinks the time is. **Wall time** is how long you have waited at your keyboard. In [chapter 7](../tutorial/07-time.md) the campaign waits twenty virtual minutes for a check that may take only a fraction of a second at your keyboard.

## Time

An instant is a nonnegative integer number of milliseconds since the start of the world. A duration is a nonnegative integer millisecond count or an integer followed by `ms`, `s`, `m`, `h` or `d`. A day is 86,400,000 ms. Logical time is independent of local time zones and daylight saving.

The virtual clock starts at zero. Suppose you ask for a ten-minute advance and there's a timer due in three minutes. Verify first lets the actors and monitors finish the work they can do now. It moves to minute three, runs the timer and lets everyone respond. It keeps doing that for each deadline on the way to minute ten.

This also applies to replies from processors and questions from investigators. If you're writing an adapter, schedule a future answer and return control. Waiting inside a processor for the clock to move can leave the clock waiting for the processor.

One message can cause several moves inside a chart before it waits for the next message. That whole reaction is called a **macrostep**. Verify lets the chart finish it. The statechart engine handles the transitions, internal events and its own timers.

When two outside messages are ready together, Verify can choose and record their delivery order. It keeps the order from each individual source and cannot reorder messages already handed over. A line after `await t.advance('14d')` runs after the timers due at that instant. See [testing deadlines](../guides/time.md) if a reply exactly on time should count.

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

An independent run starts fresh. In a persistent world, today's actions can depend on yesterday's pending sends. The application, people, services and monitors keep their state between episodes. Enumeration compares alternatives from a common starting point. Guided search uses the arrows taken so far as clues about what to try next. Two worlds that took the same arrows can still have different data.

## Recovery and checkpoints

`restart('restart')` restores the target's normal snapshot and store. `restart('rebuild')` reconstructs from the application's durable business data. The adapter owns those operations and their documented differences. Neither rolls back the observer, so a promise made before recovery remains outstanding.

A **checkpoint** saves the whole experiment at a moment when everyone has finished the work they can do now. Imagine Charlie’s worker has a retry waiting. Preserve the original job, the gateway’s remembered keys, any undelivered replies, the mailbox and its monitor.

Verify saves the application, outside services, clocks, pending work, drivers, monitors and their children. It also records which observations are still waiting, which messages have already been delivered, where to continue in the journal and how to continue generating choices. A version list called the **manifest** identifies the build, adapter, fixture, scenario, charts and generators.

Resume fails on incompatible manifests. A deliberate upgrade uses the comparison workflow, with an adapter that can migrate that checkpoint. A missing external component, unrecorded side effect or live socket prevents a reproducible fork. Each fork owns an isolated writable copy of all effects.

[Next · Command line](cli.md)
