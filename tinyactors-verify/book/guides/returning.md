# Bring a reader back with a stale link

[Book](../README.md) / Guides

Think of an issue you left open in a browser tab over a weekend. On Monday the text in the tab might be older than the text someone else sees when they open the same link.

Cy can do that too. In the reporter chart, the state called `reading` holds on to what came back when Cy opened the issue. Let's leave Cy there for a while.

## Change the order of the story

Copy [the title example](../examples/support/title.verify.mjs). Keep its people and their menus. Replace the whole episode body with these actions.

```js
const { id } = await t.act('ann', 'encounter')
await t.act('cy', 'open', { id })
await t.act('bob', 'review', { id })
await t.act('bob', 'rename')
await t.act('bob', 'share', { text: 'Run mise run build first' })
await t.advance('90d')
await t.act('cy', 'link')
```

Bob makes the change after Cy opens the link. The saved report still uses the original title. The link gives the tracker a second way to find the issue.

Ninety days means a lot of checks for new commits. Allow `{ time: '91d', steps: 2000000, choices: 2000000, wall: '10m' }` in `limits`. The course application signs Cy back in if necessary. The chart keeps its copy of the issue.

## Change what you check

The original monitor starts watching when someone reads an issue Bob has already reviewed. Here Cy saw it **before** that review. Keep the original monitor and you'll see why this matters. It never gets the opportunity it was written for.

Replace it with [receipts](../examples/support/receipts.scxml) and require `{ checked: 3, 'reply.counted': 1 }`. Look for the count on the first read, on the receipt and on the final read. Also check by eye that Cy got the original ID, the new title on the page and Bob's current advice. The count alone can't tell you those things.

For one more experiment, replace `link` with `describe`. Now Cy has only the old title. Should the tracker remember old titles? That's a product decision. Keep the linked case as a separate test while you find out.

[Back to the book](../README.md)
