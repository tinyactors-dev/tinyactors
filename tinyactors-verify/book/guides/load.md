# Exercise overlapping requests under load

[Book](../README.md) / Guides

Two people can ask about the same issue before either has received an answer. Start by making that overlap visible. A thousand sequential calls exercise a different contract.

## Establish that overlap occurred

After a successful filing, delay the first counted acknowledgement. Give Cy the link while Ann's second request is waiting. Use direct calls to expose the order of requests and replies.

```js
t.intercept({
  port: 'catalog', event: 'ledger.append', when: d => d.kind === 'counted'
}, { delay: '3s' })

await t.parallel({
  ann: a => a.call('ann', 'report_issue', { ...problem, id }),
  cy: async b => {
    await b.advance('1s')
    return b.call('cy', 'report_issue', { ...problem, id })
  },
  clock: async c => {
    await c.advance('4s')
  }
})
await t.call('public', 'get_issue', { id })
```

For concurrent advances, each branch registers a wake-up relative to its current instant. Verify drains runnable work before moving to the earliest requested instant. This schedule gives Cy a turn while the first acknowledgement is delayed. Verify the actual overlap in the event trace. A tool queue can serialize handling downstream even with overlapping client calls.

Use the [settled total monitor](monitors.md). With three successful reports at twenty minutes each, the final read should show three and sixty. A receipt accuracy check needs stronger correlation.

## Vary one dimension at a time

Hold the total request count fixed. First concentrate requests on one issue, then distribute them over separate issues. Compare mismatches, completed requests, timeouts and unresolved probes. For each error keep its first causal request and the next settled read.

For capacity measurements use real time on an isolated deployment. Record intended arrivals, actual starts, completions and rejects separately. A closed loop that sends the next request only after the last one finishes reduces its offered load just as the service slows down. Include time spent waiting for a client slot.

Measure the same workload with and without expensive probes. If a monitor falls behind, preserve the gap and mark the interval incomplete. A simulator's wall-clock throughput includes verification overhead and cannot predict customer latency.

[Back to the book](../README.md)
