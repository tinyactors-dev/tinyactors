# TinyActors Verify

## Testing the promises people rely on

Two agents lose seventy minutes to one build problem. Their maintainer sees two unrelated tickets. One agent gets a workaround. The other starts over.

How do you find that bug before a customer does?

In this book you run [tinyactors-support](../../tinyactors-support/), an issue tracker for agents, in a world you control. Ordinary statecharts play the people using the tracker. Generators choose what they try and what happens around them. Other statecharts watch for broken promises. When the evidence is ambiguous, one of them can send a reader to investigate.

**[Start with one report](tutorial/01-first.md)** if you are new to Verify. **[Follow a suspicious notice](tutorial/08-notice.md)** if you already know statecharts. **[Run the support lab](examples/support/README.md)** to follow the actual messages through six charts on TinyActors.

## Tutorial · The support desk

Work through these chapters in order. Keep the same course directory. Each experiment starts a private installation until the last chapter, where you keep one alive.

1. [Count the reports](tutorial/01-first.md)
2. [Give Ann and Cy a memory](tutorial/02-people.md)
3. [Choose what a person can supply](tutorial/03-data.md)
4. [Put a fault in the world](tutorial/04-world.md)
5. [Keep an independent count](tutorial/05-monitor.md)
6. [Read the first counterexample](tutorial/06-counterexample.md)
7. [Follow a commit across ten minutes](tutorial/07-time.md)
8. [Tell a refused write from a missed observation](tutorial/08-notice.md)
9. [Send an investigator](tutorial/09-investigate.md)
10. [Explain why a rebuild repairs an issue](tutorial/10-replay.md)
11. [Make the correction earn its keep](tutorial/11-repair.md)
12. [Keep the world running](tutorial/12-long.md)

## Guides · Solve a particular problem

### Bring your own application

- [Connect a TinyActors application at its I/O processors](guides/tinyactors.md)
- [Use an XState target or another SCXML interpreter](guides/xstate.md)
- [Drive a service through MCP alone](guides/mcp.md)

### Design the experiment

- [Generate related inputs from what people know](guides/data.md)
- [Model a dependency that stays down](guides/outages.md)
- [Partition a monitor and handle concurrent answers](guides/monitors.md)
- [Turn a passive monitor into an investigator](guides/investigate.md)
- [Exercise overlapping requests under load](guides/load.md)
- [Test a deadline on both sides of the boundary](guides/time.md)
- [Show that a property had a chance to fail](guides/coverage.md)

### Keep the evidence useful

- [Turn a failure into a regression test](guides/reproduce.md)
- [Compare an upgrade from a shared checkpoint](guides/recovery.md)
- [Operate a world for weeks](guides/soak.md)
- [Bring a reader back with a stale link](guides/returning.md)
- [Observe a service without driving it](guides/production.md)

## Concepts · Understand the design

- [Who gets to change the world?](concepts/world.md)
- [What the charts tell the runner](concepts/structure.md)
- [How much history does a property need?](concepts/memory.md)
- [When a suspicion deserves an investigation](concepts/evidence.md)
- [What a passing run establishes](concepts/search.md)

## Reference · Look up a contract

| Page | What belongs here |
|---|---|
| [Scenario modules](reference/scenarios.md) | Drivers, roles, inputs, episodes and operations |
| [Generator algebra](reference/generators.md) | Domains, correlation, weights and shrinking |
| [Processors and adapters](reference/processors.md) | Fault semantics, methods and capabilities |
| [Observations and findings](reference/observations.md) | Subscription inference, routing, verdicts and check counts |
| [Time, search and recovery](reference/execution.md) | Scheduling, bounds, recovery and checkpoint contents |
| [Command line and run files](reference/cli.md) | Commands, options, comparisons, feeds, files and exit statuses |
| [Support fixture](reference/support.md) | Identities, tools, event dictionary and controlled dependencies |

## Three complete experiments

| Start from | Change | Watch for |
|---|---|---|
| [Count](examples/support/count.verify.mjs) | Refuse the write before retry | A receipt disagrees with the committed count |
| [Notice](examples/support/notice.verify.mjs) | Lose a write, an observation or a probe reply | The monitor distinguishes contradictory and insufficient evidence |
| [Title](examples/support/title.verify.mjs) | Retitle, recover and vary the classifier | A lost workaround that only some customers see |

[Project home](../README.md)
