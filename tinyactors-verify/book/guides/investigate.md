# Turn a passive monitor into an investigator

[Book](../README.md) / Guides

You already know how to spot an announcement without a matching write. You want a single public inquiry even when a hundred copies of the same message arrive.

## Design the question first

Write a table before choosing a tool. Include at least one answer that changes your mind.

| Observation after the notice | What the parent may conclude in a quiet fixture |
|---|---|
| Same issue fixed by the announced commit | Corroborated |
| Same issue new and on the open list | Contradicted |
| Fixed by a different commit | Need the intervening history |
| Different issue returned, no access, timeout | Insufficient evidence for this notice |

The third row is easy to get wrong. “Fixed” can be true while the claim about **this** commit remains unverified. Keep a mismatched-SHA case in the investigator's tests.

## Give each party a small interface

Use [the monitor](../examples/support/monitor.scxml) as a template. Partition on the issue and fix occurrence. On entry to the investigating state, emit the suspicion, arm a private deadline and invoke a child once. A repeated notice while the parent stays in that state cannot initiate a second invocation. After completion, a new partition can start. Deduplicate repeat deliveries upstream if they can arrive that late.

Give [the child](../examples/support/investigator.scxml) the ID and a read-only identity. Permit exactly the tools the evidence table requires. Pass facts back in `donedata`. Leave the decision to the parent. This lets a different contract use the same reader.

## Test the inquiry itself

In a copy of [the notice scenario](../examples/support/notice.verify.mjs), choose `'refused'` and install this additional rule before the push.

```js
t.intercept({ port: 'probe', event: 'known_issues' }, 'silent')
```

The detail read succeeds. The list never answers. After five seconds the outcome must be inconclusive, with no `noticeContradicted`. Change the probe event to `get_issue` and check that the second read is never attempted. Then remove the rule and set `limits: { probes: 1 }`. A resource limit must also stop short of confirmation.

In a shared world, check for changes between the notice and both reads. A later legitimate regression invalidates this experiment's quiet-world premise. Retain the evidence and open a different question about ordering.

[Back to the book](../README.md)
