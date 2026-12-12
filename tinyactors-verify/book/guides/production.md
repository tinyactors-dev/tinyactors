# Observe a live service safely

[Book](../README.md) / Guide

A production observer has one job. Read events already emitted by the system. Disable the driver and any investigator capable of calling an external service.

## Decide which claim your feed supports

A signed provider receipt can establish acceptance. A controlled test mailbox can establish arrival at that mailbox. An open-tracking pixel cannot establish that every reader received the post.

Use opaque identifiers for publications, posts, recipients and provider messages. Strip body text, addresses, access tokens and signed links before recording a feed. Keep the mapping needed for authorized investigation separate.

## Distinguish redelivery from a duplicate

Suppose a webhook with event ID `w7` appears twice after the collector restarts. Deduplicate the transport envelope before sending observations to the monitor. Two distinct mailbox insertions for the same logical key must both survive that step.

A small feed for the [expectation chart](../examples/superstack/expectation.scxml) looks like this.

```jsonl
{"sequence":1,"time":0,"source":"audience","name":"expected","data":{"key":"p/42/u","version":1}}
{"sequence":2,"time":8,"source":"inbox","name":"mail.arrived","data":{"key":"p/42/u","version":1}}
```

A missing segment can hide an arrival. Track source offsets, clock uncertainty and gaps. A deadline with incomplete input deserves an inconclusive result. A duplicate witnessed by two reliable, distinct insertions can still be a confirmed failure.

See [observation feeds](../reference/cli.md#observation-feeds) for the file format and status codes.

[Back to the book](../README.md)
