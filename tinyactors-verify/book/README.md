# TinyActors Verify

## Would you send it again?

Alice publishes *Spring tides* to the 10,000 readers of *Field Notes*. The first 3,412 sends go smoothly. Then the email gateway stops replying. An operator deploys a new version. When the workers come back, Charlie’s delivery is still marked as unfinished.

Superstack has a simple promise to keep. Every subscriber should get one copy of the post.

Should the new worker try again? Charlie might already have his copy.

**[Start with Charlie’s inbox](tutorial/01-first.md)** or [try the two histories side by side](https://ta-verify.exe.xyz/lab?size=3). You can read the whole tutorial without installing anything.

## What you'll build

Superstack is a fictional newsletter service. Authors run publications. Readers subscribe to individual publications. Each published post starts a campaign. Delivery actors try to get a copy to each reader, even when the gateway goes down or workers restart.

If you've just started using XState or TinyActors, you already know the idea we'll use. An event arrives, a chart remembers something and it decides what to do next. We'll use one chart to play Alice and another to notice when Superstack breaks a promise to Charlie.

The publisher, gateway and test inboxes are separate. That lets us ask a question the sender's own records can't always answer. What actually reached the reader?

## Tutorial

### A single reader

1. [One timeout, two inboxes](tutorial/01-first.md)
2. [Let Alice publish a post](tutorial/02-people.md)
3. [Choose a reader who belongs here](tutorial/03-data.md)
4. [Lose a request or lose its reply](tutorial/04-world.md)

### Recognizing a broken promise

5. [Remember what Charlie is owed](tutorial/05-monitor.md)
6. [Why neither choice works](tutorial/06-counterexample.md)
7. [Give delivery a deadline](tutorial/07-time.md)
8. [Who should still get the post?](tutorial/08-notice.md)

### Recovery and scale

9. [Ask the gateway for evidence](tutorial/09-investigate.md)
10. [Restart in the middle of a campaign](tutorial/10-replay.md)
11. [How long does a delivery key last?](tutorial/11-repair.md)
12. [When everyone retries at once](tutorial/12-long.md)

### Build a feature and verify it

Alice needs to postpone a post after the workers have prepared it. Start with what the button promises, then run the same check against four authenticated test accounts.

13. [Can Alice still postpone?](tutorial/13-postpone.md)
14. [Verify a fix before shipping](tutorial/14-guard.md)
15. [Verify a running Superstack](tutorial/15-accounts.md)

[Try the scheduling lab](https://ta-verify.exe.xyz/postpone) · [Verify the running service](https://ta-verify.exe.xyz/postpone?case=running-old)

## Guides

Choose the problem closest to one in your own application.

### Design the experiment

- [Generate related people, posts and addresses](guides/data.md)
- [Interrupt a gateway call](guides/outages.md)
- [Watch thousands of inboxes](guides/monitors.md)
- [Investigate an uncertain delivery](guides/investigate.md)
- [Share capacity between publications](guides/load.md)
- [Test both sides of a deadline](guides/time.md)
- [Check that a test could have failed](guides/coverage.md)

### Bring your own application

- [Follow one delivery actor](guides/worker.md)
- [Run ordinary SCXML with TinyActors](guides/tinyactors.md)
- [Connect an XState application](guides/xstate.md)
- [Drive a publishing agent through MCP](guides/mcp.md)

### Run and maintain a test

- [Save and shrink a failure](guides/reproduce.md)
- [Compare workers across a deployment](guides/recovery.md)
- [Operate a world for weeks](guides/soak.md)
- [Follow a reader who changes address](guides/returning.md)
- [Observe a live service safely](guides/production.md)

## Concepts

- [Who gets to know what?](concepts/world.md)
- [What the chart can tell a generator](concepts/structure.md)
- [How much history to keep](concepts/memory.md)
- [When the evidence is incomplete](concepts/evidence.md)
- [What a passing run establishes](concepts/search.md)

## Reference

| When you need to… | Read |
|---|---|
| Check the product assumptions and event names | [Superstack contract](reference/superstack.md) |
| Connect a staging service and configure test accounts | [Account and observation contract](reference/accounts.md) |
| Read the runnable examples | [Lab files](examples/superstack/README.md) |
| Bind a chart to the world | [Scenarios and drivers](reference/scenarios.md) |
| Choose inputs that belong together | [Generators](reference/generators.md) |
| Intercept a call or connect a service | [Processors and adapters](reference/processors.md) |
| Route events and interpret findings | [Observations](reference/observations.md) |
| Control time, search and recovery | [Execution](reference/execution.md) |
| Look up a command or saved result | [Command line](reference/cli.md) |

The browser lab and Node chart checks run today. The book describes the wider Verify toolkit in the present tense so you can see how its parts fit together. The package and command line are designs. [Implementation status](../README.md)
