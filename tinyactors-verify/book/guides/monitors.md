# Watch thousands of inboxes

[Book](../README.md) / Guide

Choose a **partition**, the identity for one running copy of a monitor. For the email promise it is the publication, post and stable subscriber identity. The adapter encodes them as a single `key` on every relevant event.

```js
const inbox = monitor('expectation.scxml', {
  by: ['key'], limit: 12000, ttl: '48h'
})
```

Use a collision-free encoding. If identifiers can contain slashes, use length-prefixed components or a canonical array encoding. The lab's identifiers use a restricted alphabet.

## Create expectations from outside the sender

Materialize the audience from observed subscription changes and the publication event. Emit one `expected` per eligible reader. When a reader leaves before submission, emit `cancelled` for their outstanding copy. Retain the original key even if a worker restarts.

Leave `start` unset on the [example monitor](../examples/superstack/expectation.scxml). An arrival for someone who never subscribed should create a partition in `waiting` and report `unexpected`. Requiring `expected` to start every partition would silently discard that evidence.

## Size the monitor

Ten thousand initial readers use the default limit before a single unexpected address appears. Reserve space for surprises. A two-day horizon can also contain multiple posts. Count all live promises across those posts, including the already delivered ones still watching for duplicates.

Expiry or capacity exhaustion leaves a check inconclusive. Decide how to preserve evidence beyond the observation window, perhaps by keeping a compact durable set of delivered keys.

For concurrent changes, order subscription cutoffs by the service's committed sequence. When two feeds provide no reliable order around the cutoff, investigate both possibilities before declaring a violation.

[Back to the book](../README.md)
