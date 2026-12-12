# Compare two versions using the same first week

[Book](../README.md) / Guides

Imagine Bob installs an update on Sunday night. On Monday Ann reports the problem again. How can we tell whether the update changed what she sees?

The [weekly exercise](soak.md) saved a checkpoint at the end of day seven. Make two copies of that moment. Give one the update and leave the other alone. Ann can now live through Monday twice.

## Pick the facts Ann can compare

Save this as `view.mjs` beside `week.verify.mjs`. It takes the list of events, keeps the answers to requests for issue details and picks out the fields a reader cares about.

```js
export default function view(events) {
  return events.filter(e => e.name === 'reply.issue').map(({ data }) => ({
    title: data.title, state: data.state,
    reports: data.count, minutes: data.minutes,
    advice: data.workaround?.text ?? null
  }))
}
```

## First compare a version with itself

```sh
ta-verify compare week/checkpoints/7 --left week.verify.mjs \
  --right week.verify.mjs --view view.mjs
```

Both copies should show eight reports and 160 minutes. If they differ already, check for a clock outside your control, a shared data directory or a missing answer. Two empty lists would also be worrying. That's why the weekly exercise requires a read.

## Now change one side

Copy the scenario to `upgrade.verify.mjs`. Choose the [reindexed edition](../tutorial/11-repair.md) in the copy. Repeat the command with `--right upgrade.verify.mjs`. The course editions can read the same saved issue. If your own upgrade has to convert the stored data and that step fails, keep the failure. Starting over with an empty installation would lose the very condition we wanted to test.

Next let Bob edit the title on Monday, then let Cy report it by title. Make the same change to Monday's actions on both sides. Compare the receipt and the workaround as well as the issue page. Opening a second issue can leave the first one looking perfectly healthy.

Two independent installations can assign different numbers. If the question is whether Cy received **the same issue Ann shared**, compare that relationship within each installation. See [how Verify compares results](../reference/cli.md).

[Back to the book](../README.md)
