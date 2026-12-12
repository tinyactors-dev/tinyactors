# How much history to keep

[Book](../README.md) / Concept

How much must a test remember to catch a duplicate?

For one promise, a single bit answers “Have we seen an arrival before?” For a whole publication, the bit needs a key. For deadlines, we need the promised time. For withdrawals, we also need the order of withdrawal and submission.

A **streaming monitor** updates this information as each event arrives. It can process the next message without replaying yesterday's entire campaign.

## Three kinds of memory

| Memory | Why keep it? | When can we let it go? |
|---|---|---|
| Current monitor state | Decide what the next observation means | When the observation obligation ends |
| Recent events | Explain the path to a surprise | When the chosen diagnostic window closes |
| Reproduction journal | Recreate the choices and external effects | After the failure is resolved and a regression test exists |

A monitor can detect a duplicate long after the first arrival has disappeared from the recent history. To explain the incident, retain a pointer to that first arrival or a compact copy of its identifying facts.

## The cost of forgetting

If a monitor retires the key at midnight, a retry at 00:01 can look like a fresh message. If a gateway expires the key at midnight, that same retry can become a fresh send. These are different failures with different remedies.

Size both retention windows deliberately. See [partitioning](../guides/monitors.md) for what happens when the verifier reaches its own limits.

[Back to the book](../README.md)
