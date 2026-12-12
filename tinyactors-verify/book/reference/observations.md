# Observations, monitors and findings

[Book](../README.md) / Reference · [How to partition a monitor](../guides/monitors.md)

An **observation** is a named copy of something that happened. For instance, `reply.issue` carries the answer a reader saw. The chart can read that answer in `_event.data`. It can't change the original.

Verify records the world, source, time on the test clock and sequence number. It keeps events from each source in order. If you need to know whether a particular request caused a particular answer, match their request IDs. Two events from different sources can appear together just by chance.

## `monitor(source, options = {})`

| Option | Default | Meaning |
|---|---|---|
| `by` | None | Fields to use together as a key, such as `['id', 'sha']` |
| `start` | First matching observation for a key | Name of the event allowed to start a new copy |
| `ttl` | Unbounded | Maximum lifetime since creation, in logical time |
| `limit` | 10,000 | Maximum live partitions for this specification |
| `levels` | Event defaults below | Map of emitted names to `check`, `info`, `suspect` or `failure` |

Without `by`, Verify starts one monitor when the world starts. With `by: ['id']`, each issue gets a separate copy, called a **partition**. Verify sets the chart's `id` variable before giving it the first event. With two fields, each distinct pair gets its own copy.

Each field must be a string or a safe integer. A numeric 7 and the string `"7"` are different keys. Missing fields cause an error. Use `start` only with `by`. Until the start event arrives for a key, Verify counts earlier messages for it as unmatched.

Top-level completion publishes `done.<name>` with the key fields and the chart's `donedata`, then retires the instance. A later start can create a new instance. If duplicates can arrive, use an occurrence identifier and an explicit deduplication policy. A live partition hitting its lifetime or capacity bound makes the affected check inconclusive. Expiry is never evidence of fulfillment.

## How Verify knows what to listen for

Verify indexes the event descriptors in each monitor's own transitions, including nested and parallel states. The invoked child's document belongs to the child. Descriptors match the SCXML event name or dot-delimited descendants. `commit` matches `commit.fixed`, never `commitment`. `*` receives all permitted observations. Multiple matching descriptors on one chart deliver a single event per partition.

The adapter lists the events it can publish. A chart's own timers, internal messages, errors and child completions still come from the statechart engine. When an event arrives, the engine decides whether an arrow in the current state can handle it. If the chart discards the event, it won't get another chance at it in a later state.

## Output

A send to `urn:findings` supplies a name and data. The collector adds world, monitor, partition, sequence, time and the causal observation if available. A finding goes to the collector only. It does not circulate through wildcard subscriptions.

| Event | Default | Meaning |
|---|---|---|
| `checked`, `repeatChecked` | check | An assertion ran, even if it also emitted a failure |
| `classifierConsulted` | info | A diagnostic about the path |
| `suspect` | suspect | Evidence justifies investigation |
| Other names | failure | A violation, unless overridden by `levels` |

These conventional names are the support profile's defaults. Generic profiles default all names to failure and accept the same overrides. A final result `{outcome:'inconclusive'}` makes the run inconclusive. A completed investigation can corroborate the public state without proving a missing earlier event. Resolve a suspicion by the same monitor instance's outcome. A suspicion still pending at the bound makes the run inconclusive.

## Accounting for checks

`require` counts each observation once even if several monitors hear it. It also counts findings and monitor completions. Give these different names. If you require `checked`, receiving ten notifications won't help until the monitor actually makes a comparison. A missing minimum makes the result inconclusive. If the same run found a confirmed failure, Verify reports both and marks the run failed.

[Next · Execution](execution.md)
