# What the chart can tell a generator

[Book](../README.md) / Concept

The arrows leaving a state tell us which actions might matter next. While Alice is writing, publishing is interesting. While she waits for a reply, a connection failure or a second tab is interesting. After publication, an edit can affect a campaign already in progress.

## Use structure for exploration

Verify can inspect active driver states, their ancestors and parallel regions. It intersects the outgoing event descriptions with the inputs supplied by the test author. A chart can accept `published` without allowing the generator to invent a successful reply. That message belongs to Superstack.

A guard can still reject a generated event. A payload-dependent guard may require an identifier from a previous reply. A domain constructed from that reply reduces wasted choices.

## Use observations for the verdict

Two histories may both visit `waiting → timed out → retrying → done`. In one, the first request vanished. In the other, only the receipt vanished. Identical edges can produce different inboxes.

When a target exposes its charts, use the extra detail to find an interesting moment for a deployment. A mailbox property still works if the delivery engine changes from one actor per reader to a batch queue.

Coverage of transitions is a useful description of what ran. Coverage of the two possible timeout causes tells you whether you exercised the business risk.

[Back to the book](../README.md)
