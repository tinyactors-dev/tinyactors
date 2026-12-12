# TinyActors Verify

## What can a statechart do for a test?

Imagine you’re building an issue tracker. A user tries to report a bug. The screen says “Couldn’t save your report. Try again.” They click **Try again** and it works.

How many reports should the tracker count?

You might already know how to draw a statechart for that button. While the request is in flight, the button waits. If the request fails, the button becomes available again. In this book we’ll give two more jobs to statecharts. One will play the person clicking the button. Another will keep an independent count so it can tell us when the tracker gets the answer wrong.

You can follow along if you’ve just started using XState or TinyActors. It helps to know that an event can move a chart from one state to another. We’ll read the first chart together. You don’t need to know XML, testing theory or how to build an issue tracker.

**[Begin with a receipt](tutorial/01-first.md)**. All you need for the first chapter is a pencil or a few seconds to think. If you prefer to watch first, [open the live desk](https://ta-verify.exe.xyz/live). It keeps working while you read.

## The people at our support desk

Ann and Cy are developers trying to run a set of examples. Each uses a software agent that can file reports and read replies on their behalf. Bob maintains the examples. He uses the tracker to decide what to fix and to tell people how to get unstuck in the meantime.

The tracker is a real application called [tinyactors-support](../../tinyactors-support/). The people and their reports are part of a private test installation. You can give them a very bad day without bothering anyone who uses the public service.

## Tutorial

Each chapter starts with a question about these people. You can read straight through, try the [browser lab](https://ta-verify.exe.xyz/lab), or [run the charts locally](examples/support/README.md). The lab starts fresh when you press Run. The live desk keeps the same issue between visits.

1. [Can we trust the number on a receipt?](tutorial/01-first.md)
2. [Give a reader a memory](tutorial/02-people.md)
3. [Let the reader choose what to do](tutorial/03-data.md)
4. [What if the database says no?](tutorial/04-world.md)
5. [Teach a chart to keep count](tutorial/05-monitor.md)
6. [Explain the extra report](tutorial/06-counterexample.md)
7. [Wait for a fix to arrive](tutorial/07-time.md)
8. [What does a missing event mean?](tutorial/08-notice.md)
9. [Ask a second reader to check](tutorial/09-investigate.md)
10. [Find out why a workaround disappeared](tutorial/10-replay.md)
11. [Test an explanation](tutorial/11-repair.md)
12. [Keep the desk open](tutorial/12-long.md)

## Guides

Choose a guide when you have a task in mind. For a first experiment of your own, start with the choices a person can make and the answers they can see.

### Design a test

- [Choose values that belong together](guides/data.md)
- [Give a dependency an outage](guides/outages.md)
- [Follow more than one issue at a time](guides/monitors.md)
- [Ask for more evidence](guides/investigate.md)
- [Try overlapping requests](guides/load.md)
- [Test just before and after a deadline](guides/time.md)
- [Check that your test could have failed](guides/coverage.md)

### Bring your own application

- [Connect a TinyActors application](guides/tinyactors.md)
- [Connect XState or another statechart library](guides/xstate.md)
- [Use only the tools an agent can call](guides/mcp.md)

### Work with a running system

- [Save a bug so you can test the fix](guides/reproduce.md)
- [Compare an upgrade with the previous version](guides/recovery.md)
- [Operate a world for weeks](guides/soak.md)
- [Bring a reader back with a stale link](guides/returning.md)
- [Observe a service without sending it requests](guides/production.md)

## Why it works

- [Who gets to change the world?](concepts/world.md)
- [What can we learn from the shape of a chart?](concepts/structure.md)
- [How much history does a property need?](concepts/memory.md)
- [When is it worth investigating?](concepts/evidence.md)
- [What does a passing run establish?](concepts/search.md)

## Reference

The examples use JavaScript to describe a test and SCXML to write down the charts. Come back here when you need an exact spelling, default or rule.

| I want to… | Look here |
|---|---|
| Write my first test file | [Scenarios and drivers](reference/scenarios.md) |
| Generate a few possible inputs | [Generators](reference/generators.md) |
| Connect a service or interrupt a write | [Processors and adapters](reference/processors.md) |
| Check what a monitor receives and reports | [Observations and findings](reference/observations.md) |
| Control time, search or recovery | [Running experiments](reference/execution.md) |
| Look up a command or read a saved result | [Command line](reference/cli.md) |
| Look up the tracker's people, tools and events | [Support fixture](reference/support.md) |

[Project home](../README.md)
