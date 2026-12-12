# Generate related people, posts and addresses

[Book](../README.md) / Guide

Try to generate a test where a single reader receives two newsletters in the same minute. Choosing two email addresses independently would almost always miss the interesting relationship.

## Start with the shared fact

Choose the reader first. Then choose two of their subscriptions. This binding excludes people with only one subscription, while still allowing the same author to own both publications.

```js
import { pick, record } from '@tinyactors/verify'

const readers = [
  { id: 'dana', subscriptions: ['field-notes', 'night-shift'] },
  { id: 'eli', subscriptions: ['night-shift'] }
]
const overlap = pick(readers.filter(r => r.subscriptions.length > 1))
  .flatMap(r => pick(r.subscriptions).flatMap(first => record({
    subscriber: r.id, first,
    second: pick(r.subscriptions.filter(id => id !== first))
  })))
```

This tiny domain has two answers. They differ in which newsletter publishes first. Keep the order. A collision in a provider's key table might always suppress the second message.

## Use the relationships after publication

Ask each author to publish. Keep the identifiers from the two successful replies. Give the posts the same title and, if your service numbers posts within a publication, the same local number. Dana still expects two distinct emails. A key built only from the local number and Dana's account would lose one.

If a choice changes during [shrinking](reproduce.md), derive both publications again from the selected reader. Never carry a post identifier into another installation just because the first run returned it.

See the [generator reference](../reference/generators.md) for stable labels, empty choices and how domains shrink.

[Back to the book](../README.md)
