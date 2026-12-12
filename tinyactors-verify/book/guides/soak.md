# Keep an experiment running for weeks

[Book](../README.md) / Guides

[The live desk](https://ta-verify.exe.xyz/live) lets you watch a single issue collect reports at a steady pace. You can run it on your own machine too. See [the project instructions](../../README.md). Use it to study what happens when the process runs for a long time.

Sometimes the question is about the passage of time **inside** the application. What will Ann see a week from now? For that question we can move the test clock ahead by a day after each visit.

## Make one day predictable

In the [Verify course project](../reference/cli.md), save this as `week.verify.mjs`. We’re using the report and the independent count from [chapter 1](../tutorial/01-first.md). Each visit costs Ann twenty minutes. Nobody fixes the issue during this exercise.

```js
import { scenario, monitor } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

const problem = {
  repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
  title: 'Examples fail on first run', kind: 'tooling', minutes: 20
}

export default scenario({
  target: support(),
  limits: { steps: 20000, choices: 20000 },
  monitors: { receipts: monitor('receipts.scxml') },
  require: { checked: 1, 'reply.issue': 1 }
}, async t => {
  const result = await t.call('ann', 'report_issue', problem)
  await t.call('public', 'get_issue', { id: result.id })
  await t.advance('1d')
})
```

Most of the steps happen while Ann is away. Remember the ten-minute check for new code? That's 144 opportunities to wake up in one day. We allow plenty of room for those background messages.

## Save the whole desk

```sh
ta-verify run week.verify.mjs --world desk --episodes 7 --checkpoint 1 --out week
ta-verify inspect week
ta-verify resume week/checkpoints/7 --episodes 7
```

The name `desk` tells Verify to keep one installation. The first command gives it seven days. A **checkpoint** saves the application, the people, the clock, the outside services and the monitors together. Here we save one at the end of each day.

Check that day seven ends with seven reports and 140 minutes. After resuming for another week, look for fourteen and 280. Fewer reports could mean that the application lost data. A monitor expecting only seven at the end of week two might have lost its own memory. Check both sides before blaming the application.

## Before leaving it overnight

Try restoring a checkpoint while you're still there to see the result. Check the size of the saved files, how long each day takes and how many checks actually run. Keep the checkpoints needed by unresolved bugs. If the desk is still busy but the number of completed checks stops growing, find out which answer a monitor is waiting for.

When that routine is working, try [leaving a reader away for three months](returning.md) or [comparing an upgrade](recovery.md).

[Back to the book](../README.md)
