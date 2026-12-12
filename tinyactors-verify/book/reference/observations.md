# Observations, monitors and findings

[Book](../README.md) / Reference · [How to partition a monitor](../guides/monitors.md)

An observation is a name and immutable data. The runner assigns a world ID, sequence number, logical time and source. The chart receives the payload in `_event.data`. A source's sequence is preserved. A recorded order between independent sources does not establish causality. Use a request, issue, commit or upload identifier to establish the relationship.

## `monitor(source, options = {})`

| Option | Default | Meaning |
|---|---|---|
| `by` | None | Ordered list of top-level payload fields forming a typed tuple |
| `start` | First routable observation for keyed monitors | Exact name that may open a new partition |
| `ttl` | Unbounded | Maximum lifetime since creation, in logical time |
| `limit` | 10,000 | Maximum live partitions for this specification |
| `levels` | Event defaults below | Map of emitted names to `check`, `info`, `suspect` or `failure` |

Without `by` the monitor starts once when the world starts. With `by`, the first eligible matching observation creates an instance, initializes data variables named by the key fields, then delivers that same event. Keys use strings or safe integers. A missing key is a routing error. Filter or normalize unrelated payloads at the adapter. Use `start` with `by` only. Events for unopened keys before `start` increment an unmatched counter.

Top-level completion publishes `done.<name>` with the key fields and the chart's `donedata`, then retires the instance. A later start can create a new instance. If duplicates can arrive, use an occurrence identifier and an explicit deduplication policy. A live partition hitting its lifetime or capacity bound makes the affected check inconclusive. Expiry is never evidence of fulfillment.

## Subscription inference

Verify indexes the event descriptors in each monitor's own transitions, including nested and parallel states. The invoked child's document belongs to the child. Descriptors match the SCXML event name or dot-delimited descendants. `commit` matches `commit.fixed`, never `commitment`. `*` receives all permitted observations. Multiple matching descriptors on one chart deliver a single event per partition.

The adapter declares the available external names. Internal raises, private deadlines, invocation completion and execution errors remain interpreter events. The router never fabricates them. Static interests are an upper bound. The SCXML interpreter evaluates the active configuration, conditions and priorities. An event discarded in the current state is consumed, never saved for a later state.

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

`require` counts distinct delivered observations before fan-out, collector emissions and monitor completions. Use distinct names across these channels. Missing a minimum is inconclusive. Extra notifications cannot satisfy a requirement for a completed check unless the chart actually emits one. A confirmed failure takes precedence over incomplete coverage in the run verdict. Both are reported.

[Next · Execution](execution.md)
