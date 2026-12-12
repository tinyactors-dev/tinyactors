# Who gets to change the world?

[Book](../README.md) / Concepts

Ann can report a problem. Bob can rename it. GitHub can return a commit. The catalog can refuse a write. The support application decides whether any of this adds up to a fixed issue.

This division of authority is the starting point for a verification scenario. Draw it before writing a generator.

```mermaid
flowchart LR
  G[Generated decisions] --> P[People]
  P -->|tool calls| A[Support]
  A -->|answers| P
  A <-->|processor requests and replies| W[Catalog, GitHub, classifier]
  G -->|conditions| W
  P -.->|calls and receipts| O[Observations]
  W -.->|effects| O
  O --> M[Monitors]
  M --> F[Findings]
  M -->|invoke| I[Investigator]
  I -->|public read| A
  A -->|private answer| I
  I -->|completion| M
```

A **world** is one continuing set of participants, dependencies and clocks surrounding an application. A verification checkpoint includes both the world and the application. A **scenario** describes how to set them up and what an episode does. An episode can end while a person is still waiting for an answer.

| Owner | Retains | Lifetime |
|---|---|---|
| Reporter | Last issue read, saved report | Until the person finishes or leaves |
| Adapter | Sessions, effect channels, dependency state | Across application restarts as the deployment allows |
| Application | Its business state | Governed by its own recovery policy |
| Monitor | Evidence needed for the next comparison | Until completion, expiry or world end |
| Investigator | Temporary observations for one suspicion | Until completion or parent exit |
| Runner | Decisions, coverage and evidence | According to run retention |

The separation buys a useful form of independence. A maintainer can rewrite the issue chart while keeping every participant and customer promise. A tester can replace the catalog with a faulting stand-in while keeping the application's handling of that fault. A service with no exposed chart can still participate through its public protocol.

When an experiment seems impossibly convenient, ask who supplied the crucial fact. Generating an internal `ledger.written` notification bypasses the very fault a customer might encounter. Refusing the requested operation at its processor leaves the application's reaction open to discovery.

See [connecting TinyActors](../guides/tinyactors.md) and [the observation contract](../reference/observations.md).

[Back to the book](../README.md)
