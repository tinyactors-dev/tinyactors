# 6. Read the first counterexample

[Book](../README.md) / Tutorial · [Previous · Keep an independent count](05-monitor.md)

Run the two cases again in a fresh output directory.

```sh
ta-verify run count.verify.mjs --strategy enumerate --out counts
ta-verify inspect counts
```

In the summary find the first confirmed event. It carries the name `wrongCount` and the pair `expected=2 observed=3`. The journal is `counts/failures/1.journal`. Keep it.

## What would you tell Cy?

> Your retry succeeded. The receipt says three people reported the problem. The tracker has only two reports totaling seventy minutes.

There's already a mistake in that explanation. A report is an occurrence. One person can report a problem twice. Change “three people” to “three reports” before filing the bug. Properties often get more precise when you try to explain the consequence to a user.

We know the customer saw an incorrect answer. We know the stored row agrees with the two successful writes. We do not yet know *why*. Only now open the application's [issue chart](../../../tinyactors-support/charts/issue.scxml). Find the `report` transition on the compound state `open`. It increments the actor's count and adds the reporter before it sends the append. A refused write leads to a failed answer. The next report can inherit the earlier increment.

The chart suggests a prediction. Two refusals before a success should produce four on the receipt and two on the read.

## Test the prediction

Copy `count.verify.mjs`. Replace the interception and the last two lines of the episode with this fragment.

```js
t.intercept({
  port: 'catalog', event: 'ledger.append',
  when: d => d.kind === 'counted'
}, 'refuse', { times: 2 })

let r = await t.act('cy', 'describe')
for (let i = 0; i < 2 && r.answer === 'failed'; i++) {
  r = await t.act('cy', 'retry')
}
```

| Refusals | Expected reports | Receipt in the teaching tracker | Read after the receipt |
|---:|---:|---:|---:|
| 0 | 2 | 2 | 2 |
| 1 | 2 | 3 | 2 |
| 2 | 2 | 4 | 2 |

You now have a dose-dependent failure, a control case and a small reproducer. A useful bug report includes the definite pre-commit failure, the successful retry and the final read. Without the final read an engineer might spend the afternoon looking for a duplicate row.

Keep the monitor when the application is repaired. It is independent of where a future implementation stores its provisional count.

---

[Next · Follow a commit across ten minutes](07-time.md)
