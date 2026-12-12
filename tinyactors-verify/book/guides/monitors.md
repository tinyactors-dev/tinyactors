# Follow more than one issue at a time

[Book](../README.md) / Guides

Suppose Ann reports a build problem and Cy reports a spelling mistake. Both issues have one report. If we add the reports together, we'll expect two on each page and complain about both of them.

## Keep a separate count for each issue

The original [receipts chart](../examples/support/receipts.scxml) follows the first issue it sees. Make a copy called `per-issue.scxml`. In the declaration of `id`, remove `expr="null"` so Verify can supply the ID. Keep the assignment on the first filing.

```js
const receipts = monitor('per-issue.scxml', {
  by: ['id'], start: 'commit.filed', limit: 5000
})
```

This is called **partitioning**. Imagine putting each incoming message into a folder marked with its issue number. Each folder has its own copy of the monitor. `by` tells Verify how to find the folder. `start` tells it when to open a new one. `limit` bounds how many can be open at once.

Try a limit of one and file two different issues. We can't safely answer questions about both now. Expect an inconclusive result. If you're joining a desk with existing reports, start from a saved count and the corresponding place in the event stream, or limit your promise to new issues.

## Two people can also write to the same issue

A different problem comes up if Ann and Cy submit reports at nearly the same time. Ann's report brings the count to two. Cy's brings it to three. Cy gets the faster reply. When Ann's receipt arrives with a perfectly good two, our simple monitor already expects three.

For your first test, wait until both people have finished and check the issue page. In the copied chart, take `reply.counted` out of the comparison transition. Keep `reply.issue` and the transitions that add up saved reports.

After Ann files the first report and you have its `id`, let the two people act together.

```js
await t.parallel({
  first: a => a.call('ann', 'report_issue', { ...problem, id }),
  second: b => b.call('cy', 'report_issue', { ...problem, id })
})
await t.call('public', 'get_issue', { id })
```

Require two counted answers and a completed comparison. Keep other writers away until the read finishes. This test checks the final total. Keep the original one-person-at-a-time test too, because it can still catch a wrong receipt.

To check every overlapping receipt, you need a way to link a particular write to a particular reply. If both carry the same request ID, keep the count at the moment that request was saved and compare it when the answer arrives. Decide how long to keep waiting for missing replies.

One last check for a real event feed. A repeated delivery of the same saved change should add one report in total. Two separate writes with identical contents should add two. Use the source's message identity to tell them apart.

[Back to the book](../README.md)
