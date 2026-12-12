# Share capacity between publications

[Book](../README.md) / Guide

The first question for a shared queue is “How long did the smallest customer wait?” Build a scenario where both campaigns are ready at the same instant.

## Create competing work

Alice has 6,571 attempts left. Bob has 37. Put them in separate publication queues behind a single gateway. Give the gateway 100 slots per second and a fixed one-second trip to the inbox. Disable faults for the first comparison.

```js
await t.parallel({
  large: t => t.act('alice', 'publish', {
    publication: 'field-notes', title: 'Spring tides'
  }),
  small: t => t.act('bob', 'publish', {
    publication: 'night-shift', title: 'Last train'
  })
})
```

Configure both audiences in the fixture first. Hold the dispatch gate closed until both requests are ready. Record the gate opening as time zero. Otherwise, a scheduler that happened to start Bob first could hide starvation.

## Compare two policies

With Alice first in a single queue, Bob’s first slot is in the 66th batch. Alternating publications while both have work gives Bob a slot in the first batch. Keep the same total number of gateway slots in each run.

Measure first arrival for each campaign, last arrival, oldest outstanding promise and attempts per accepted message. Set a concrete budget, such as Bob's first delivery within 30 seconds of recovery. Then vary the number of publications.

## Bring back failures

Release all retry timers together, then try spreading them across a short random interval. Keep the random choices so a bad burst can be replayed. A good average can hide a minute in which every submission was refused. Inspect the busiest second too.

[Back to the book](../README.md)
