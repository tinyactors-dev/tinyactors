# When a suspicion deserves an investigation

[Book](../README.md) / Concepts

Consider two installations. In one, the database refuses a write and Ann still gets a fix notice. In the other, the write succeeds and an overloaded collector drops its observation. To the publication monitor both histories are initially the same.

```text
notice.fixed(issue, sha)
```

No function of that prefix can reliably distinguish the histories. More clever assertions over the same input cannot supply the missing bit. The useful next move is an **experiment**.

[The investigator](../examples/support/investigator.scxml) is a driver whose initial situation comes from the monitor. Its authority is that of an anonymous reader. The monitor asks it to look up the issue, and it returns observations to the parent. The parent evaluates those observations against the original suspicion.

## The strength of an answer

A matching fixed detail corroborates the current state. It leaves the order of publication and persistence unknown. A new detail plus a matching open listing contradicts the notice in a quiet, immediately consistent world. A failed public read leaves an open question. The same observations warrant weaker conclusions on an eventually consistent replica.

Time and identity matter. A regression between the notice and the read can explain an open issue. Two fixes for the same issue need distinct occurrence keys. A single fix can generate several notices. A trace showing a write at one machine and a read at another cannot establish causality from their wall-clock timestamps alone.

## The cost of asking

A signed-in read can acknowledge a person's outstanding notifications. An anonymous read may still warm a cache. An investigation can alter the future it observes. Bound its authority, record its requests separately and cancel it when the parent leaves. Keep its outputs off the participant stream to prevent an inquiry from triggering itself.

For a costly question, fork a checkpoint before asking. Run one branch without the probe and compare the subsequent user actions. That can establish that an investigation changed the experiment. It cannot recover an unobserved past.

Try [the four outcomes](../tutorial/09-investigate.md) and [passive observation](../guides/production.md).

[Back to the book](../README.md)
