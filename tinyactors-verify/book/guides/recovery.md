# Compare an upgrade from a shared checkpoint

[Book](../README.md) / Guides

A customer has been filing reports for months. You need to know whether the new service interprets their existing data differently. A clean install misses the migration. Two independent copies of the same seed can miss the customer's history.

## Choose where to split

Use the checkpoint from [chapter 12](../tutorial/12-long.md). First compare a build to itself. Save `view.mjs` next to `week.verify.mjs`.

```js
export default function view(events) {
  return events.filter(e => e.name === 'reply.issue').map(({ data }) => ({
    title: data.title, state: data.state,
    reports: data.count, minutes: data.minutes,
    advice: data.workaround?.text ?? null
  }))
}
```

```sh
ta-verify compare week/checkpoints/7 --left week.verify.mjs \
  --right week.verify.mjs --view view.mjs
```

You should see matching eighth-day reads with eight reports and 160 minutes. If the comparison fails, look for an unrecorded clock, nondeterministic stand-in, shared directory or missing observation. Two empty views on this scenario also mean the experiment is broken. Keep the requirement for a read.

## Introduce the change

Copy the scenario to `upgrade.verify.mjs`. Select the reindexed edition there. Repeat the command with `--right upgrade.verify.mjs`. The course editions accept the same checkpoint for this unedited issue. The migration restores the component using the catalog row. A failed migration stops that branch. Starting a fresh world would discard the test.

A matching result is valuable but narrow. Exercise an edit **after** the fork too. Put identical new episode code in the two comparison modules. Read the issue, retitle it and use Cy's title-only route with the classifier offline. Keep the observation and role contracts compatible. Compare the receipt's relationship to the original issue and the advice, in addition to the next detail read. A newly filed second issue can leave the first one looking entirely healthy.

## Keep evidence comparable

Project generated IDs to relationships like “same as the link.” Preserve repository identity, costs and text that matter to customers. If a changed reply leads one participant down a new path, identify the first differing observation. A later unmatched decision makes a paired continuation inconclusive. The two individual runs can still be useful. See [comparison rules](../reference/cli.md).

[Back to the book](../README.md)
