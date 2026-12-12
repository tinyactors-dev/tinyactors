# Bring a reader back with a stale link

[Book](../README.md) / Guides

A person who has been away for three months has two kinds of memory. The tracker has their account and unseen updates. The person has an old message with a title and a link. Replaying a login restores only the first.

## Keep the reader alive

Copy [the title experiment](../examples/support/title.verify.mjs). Move Cy's `open` to immediately after Ann's filing. Have Bob rename the issue and share the workaround while Cy is away. Remove the original recovery and read block. Keep Cy in `reading` through the interval.

```js
const { id } = await t.act('ann', 'encounter')
await t.act('cy', 'open', { id })
await t.act('bob', 'review', { id })
await t.act('bob', 'rename')
await t.act('bob', 'share', { text: 'Run mise run build first' })
await t.advance('90d')
await t.act('cy', 'link')
```

Set the episode limits to accommodate the interval, for example `{ time: '91d', steps: 2000000, choices: 2000000, wall: '10m' }`. The fixture refreshes Cy's login when needed. The existing driver still holds the original issue object. In a real client you might store that link in a message and start a new driver with it.

## Change the promise with the precondition

Replace the repeat monitor with [receipts](../examples/support/receipts.scxml) and require `{ checked: 3, 'reply.counted': 1 }`. The original repeat monitor arms on a triaged read. Cy read a new issue, before the edit. An unmodified experiment would go inconclusive.

Inspect the linked request, its counted receipt and the detail Cy reads afterward. Look for the original ID, the new title on detail and Bob's current advice on the receipt. The three count checks alone cannot establish all of these. To automate the stronger promise, arm a monitor on Bob's successful change, remember the advice from the acknowledged request and compare the next linked reply for that issue.

Now substitute `describe`. Cy is supplying an old title without an ID. Does support promise old titles remain aliases? Keep that outcome as a policy question until you know. The direct link case already has a useful answer, independently of any decision about aliases.

[Back to the book](../README.md)
