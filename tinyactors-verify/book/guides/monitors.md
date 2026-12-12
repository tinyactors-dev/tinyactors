# Partition a monitor and handle concurrent answers

[Book](../README.md) / Guides

[The receipts chart](../examples/support/receipts.scxml) follows the first issue in an empty world. Extend it in two distinct steps. More issues require routing. More writers require a better definition of the comparison.

## One statechart per issue

Keep the `id` data variable and remove its `expr="null"` initializer so the partition can supply it. Keep the assignment on `commit.filed`. Register the copy like this.

```js
const receipts = monitor('per-issue.scxml', {
  by: ['id'], start: 'commit.filed', limit: 5000
})
```

Verify discovers interested event names from the chart. The key selects the instance. Two reporters looking at the same issue reach the same count. A read of an issue filed before observation began is unmatched. Bootstrap from a consistent export and its stream position, or declare the population to be new filings only.

Inject a repeated delivery with the same source sequence at the adapter. Deduplicate before counting. Send a second legitimate report with identical data and a **new** sequence. It should add one. A global sequence can skip numbers because unrelated issues share it. Detect gaps on the complete source stream before filtering.

## Two writers on one issue

Suppose Ann's write produces count 2 and Cy's produces 3. Cy's receipt arrives first. The latest count is 3 when Ann receives 2. The serial chart would accuse a correct service.

For a simple concurrent test, remove `reply.counted` from the comparison transition. Keep `reply.issue` and the commit transitions. After filing the initial issue, use two authenticated roles and wait for both operations.

```js
await t.parallel({
  first: a => a.call('ann', 'report_issue', { ...problem, id }),
  second: b => b.call('cy', 'report_issue', { ...problem, id })
})
await t.call('public', 'get_issue', { id })
```

Require two counted answers and one completed comparison. No other writers may start before the read. This checks the settled total. It deliberately gives up checking individual receipts.

For receipt accuracy under overlapping writes, arrange for a shared operation ID on the write acknowledgement and the reply. Save the count at that commit until its receipt arrives. Account for missing replies with a deadline. If that correlation is unavailable, keep the serial receipt test alongside the concurrent total test.

## Retire carefully

An issue can outlive an episode. Close the partition only on a terminal business fact or after persisting its sufficient state. Test capacity by setting `limit: 1` and opening two issues. The second should cause an inconclusive check. Silent eviction would manufacture an empty history.

[Back to the book](../README.md)
