# 3. Choose a reader who belongs here

[Book](../README.md) / Tutorial · [Previous · Let Alice publish a post](02-people.md)

Suppose we ask a generator to choose an author, a publication and a subscriber independently. It might ask Bob to publish in Alice’s newsletter, then wait for a copy in the inbox of someone who never signed up.

That could be a useful permissions test. Today we want a real subscriber waiting for a real post. Start with a tiny address book.

| Publication | Author | Subscribers |
|---|---|---|
| Field Notes | Alice | Charlie, Dana |
| Night Shift | Bob | Dana, Eli |

Dana belongs to both. That makes her an excellent person to follow if two newsletters publish at once.

## Choose in an order that preserves the relationships

A **generator** describes values a test can try. The Verify examples use JavaScript. `pick` chooses a row. `flatMap` lets the next choice depend on it.

```js
import { pick, record } from '@tinyactors/verify'

const publications = [
  { id: 'field-notes', author: 'alice', members: ['charlie', 'dana'] },
  { id: 'night-shift', author: 'bob', members: ['dana', 'eli'] }
]
const visit = pick(publications).flatMap(p => record({
  publication: p.id,
  author: p.author,
  subscriber: pick(p.members)
}))
```

Try listing the possible visits. There are four. Each is a path through the table. Once you've chosen a row, both the owner and the list of names come from it.

## Let the application supply the last value

We know which publication Alice owns before she presses Publish. We don't know the identifier of her new post until Superstack replies.

```js
const v = t.draw('visit', visit)
const receipt = await t.act(v.author, 'publish', {
  publication: v.publication, title: 'Spring tides'
})
await t.call(v.subscriber, 'readPost', { post: receipt.post })
```

This fragment assumes both authors are bound to drivers and publication succeeds. If the publication can be rejected, handle that reply before asking anyone to read it.

One distinction matters here. The address book describes the starting world. After a reader leaves, a fresh choice about today's members needs today's list. An audit of yesterday’s campaign still needs yesterday's list. Keep both. In chapter 8 the difference will decide who gets an unwanted email.

---

[Next · Lose a request or lose its reply](04-world.md)
