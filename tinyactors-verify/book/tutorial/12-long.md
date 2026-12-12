# 12. Keep the world running

[Book](../README.md) / Tutorial · [Previous · Make the correction earn its keep](11-repair.md)

What happens if the same installation breaks every morning for a week? A fresh database per run cannot answer that. Save the following as `week.verify.mjs`.

```js
import { scenario, monitor } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  limits: { steps: 20000, choices: 20000 },
  monitors: { receipts: monitor('receipts.scxml') },
  require: { checked: 1, 'reply.issue': 1 }
}, async t => {
  const result = await t.call('ann', 'report_issue', {
    repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
    title: 'Examples fail on first run', kind: 'tooling', minutes: 20
  })
  await t.call('public', 'get_issue', { id: result.id })
  await t.advance('1d')
})
```

```sh
ta-verify run week.verify.mjs --world desk --episodes 7 --checkpoint 1 --out week
ta-verify inspect week
ta-verify resume week/checkpoints/7 --episodes 7
```

Read the last `checked` record before the first stop. In the course fixture it reports seven occurrences and 140 minutes. After resuming, the fourteenth read reports fourteen and 280. The issue stays open. The fourteen-day closure timer applies to **fixed** issues.

The first day contributes one check. Later days contribute two because a `counted` receipt also carries a count. The monitor remembers the first filing across all fourteen episodes. It needs four scalar values. You can keep a year's worth of evidence elsewhere without replaying a year's worth of events before each comparison.

## Make tomorrow interesting

In a separate run, use a driver that can leave a failed request pending overnight. Keep a maintainer active in a second role. Advance past a release, open the link from yesterday's message and try the saved request. A new world per action would lose exactly the connection you care about.

You now have three useful scales of experiment. Keep the short witnesses in continuous integration. Enumerate the small tables when policy or routing changes. Use a [long-lived installation](../guides/soak.md) to find interactions you have yet to name. When you find one, bring it back to the smallest world where a person can see it.

---

[Choose a guide](../README.md)
