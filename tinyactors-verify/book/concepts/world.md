# Who gets to change the world?

[Book](../README.md) / Concepts

Say we're testing whether the tracker tells Ann about a new fix. We could start by sending the tracker a message saying “issue fixed.” That's convenient. It's also a little like testing a doorbell by walking inside and telling someone there's a visitor.

Where does the news usually come from? Bob pushes code. The tracker looks at GitHub. A message on a commit mentions Ann's issue. The tracker asks its database to save a change. Ann visits. Any of those steps might explain why Ann missed the news.

## Where to start a test

Choose a point in the story that gives the application a chance to make the mistake you're looking for. If the question is about spotting a fix in GitHub, give GitHub the commit and let the tracker look for it. If the question is simply how Ann's agent displays a notification, a saved sample notification might be enough.

The **world** is the part of the story surrounding the application. It includes people, services and a clock. Here's how the pieces fit together.

```mermaid
flowchart LR
  P[People] -->|ask| S[Support]
  S -->|answer| P
  S <-->|read and write| D[Database]
  S <-->|check for changes| G[GitHub]
  P -.->|requests and replies| M[Monitor]
  D -.->|saved changes| M
  M -->|needs more evidence| I[Extra reader]
  I -->|look up issue| S
  M --> F[Findings]
```

The dotted arrows give the monitor a copy of something that happened. The monitor can't make a write succeed by wishing for it. That independence makes its count useful.

## What should survive a restart?

| Who remembers? | What they keep | When they can forget |
|---|---|---|
| Cy | A link, title and report to retry | When Cy finishes or leaves |
| Tracker | Issues and changes | According to its own storage policy |
| Monitor | The figures needed for its next comparison | When the promise ends or its state is saved safely |
| Investigator | Answers to one short inquiry | When it finishes or its parent stops it |
| Test runner | Choices and evidence for explaining a failure | When the record is no longer needed |

If the tracker restarts while Cy is reading, Cy still has the link. That's a good reason to run the test's people and monitors separately from the tracker. [The recovery exercise](../guides/recovery.md) uses that separation to compare two versions of the same product.

[Back to the book](../README.md)
