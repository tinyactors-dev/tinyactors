# Verify: every tinyactors application, simulated, fuzzed and seen

**Status:** Sketch (2026-12-13). Supersedes [the model checker](model-checking.md),
whose TLA+ results and measured costs it keeps by reference. Nothing here is decided.
**Touches:** tinyactors-verify (a package, a visualization, its book), every
binding (a choice processor), the core's tracing (trace context through
failed and late sends, unverified), tinyactors-support and its Obsidian
plugin (the first worlds), the `using-tinyactors` skill.

Verify turns any tinyactors application into a simulation that an agent
fuzzes and a person explores. An agent building the application calls it
in its loop while it writes the code, after each change as it would run a
focused test, and fixes what it finds before it moves on. It never writes
a fake with scripted faults, a fuzz harness or a shrinker of its own: for
the user there are simply no bugs. A person opens the same
simulation in a visualization, acts in it as any participant, breaks or
slows the links between systems, and watches cause and effect at the zoom
level they need. The same visualization shows a live system, with its
promises and metrics on top.

Four things make this possible for every application without asking its
author for much:

1. **Charts are data.** Verify's own parts are charts: models of the
   services the application uses (world processors), the people and
   operators who act (drivers), and the promises it keeps (monitors).
   They load into the application's own host, beside its charts, in
   whatever runtime it ships on.
2. **Every effect crosses one boundary.** An application reaches the
   outside only through I/O processors and inputs (ADR 0014, ADR 0017),
   and time is the host's clock. Verify wraps that boundary in a network
   layer whose behavior is a choice.
3. **The core records cause and effect.** Every macrostep, transition,
   send and its causing step is in the core's trace (ADR 0006), the same in
   a simulation and in production. One visualization reads it in both.
4. **A run is its choices.** With a seeded datamodel and the host's clock,
   a run is replayed from its journal of choices, so a finding is a
   replayable trace and the visualization can rewind.

## Whom it serves, and who pays

- **First: the application developer, usually an agent.** It writes the
  charts, a world processor chart per service the application uses, and
  monitors for the promises the product makes, as the `using-tinyactors`
  skill would ask. Verify fuzzes them in seconds, inside the agent's edit
  and check loop, and hands back each failure as a shrunk, replayable
  trace. Today an agent that wants this reinvents it: the stand-ins above
  are hand-made, and a fuzzer for tinyactors-support written during this
  proposal's discussion took 230 lines to reach its first finding.
- **Then the person who owns the product** and asks "what happens when I
  publish from my phone while offline?" or "what happens when the server
  cannot reach GitHub for an hour?". They never read a chart.
- **Then the operator,** who watches the live system in the same picture,
  with its invariants and metrics.
- **What answers them today:**
  - hand-written stand-ins with scripted faults: `FakeSite`'s `faults`
    counters and `hold()` (`tinyactors-support/lib/processors/standins.mjs:195-290`),
    `FakeGitHub`'s `faults` (`:13-130`), the plugin's `standIn` and its
    `script` of fates (`tinyactors-support/obsidian/test/publication.test.mjs:15-90`),
    each test asserting the outcome its author expected for its script;
  - property tests over generated runs (`website/examples/property/`);
  - `tinyactors lint` and `tinyactors path` for one chart without data;
  - OTLP traces in whatever backend the operator runs, which know nothing
    of charts or promises.
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event in production | nothing in the application; the live view costs what its tracing detail costs, which `traceConfigure` and `traceWatch` already bound |
  | core | trace context kept through a failed, late or duplicated send (unverified whether it already is); nothing else known: a binding's I/O processor already gets `receive(send)` with `send.answer()` and `send.fail()` (`@tinyactors/node` `index.d.ts:336-344`, `:555`), which is all the network layer needs |
  | every binding | a choice processor, `urn:tinyactors:choose` (new binding API: the maintainer's call); possibly a seeded `Math.random` for a runtime's own datamodel (open question 3) |
  | the application author | a world processor chart per service, a monitor per promise, a driver per kind of participant; optional metadata for the picture |
  | tinyactors-verify | a package (the network layer, the choice source, the journal, replay, shrinking), the visualization, adapters for systems it cannot load into |

- **Out of scope:** proving a property for every run (exhaustive search can
  come back as a strategy over the same simulation), refinement against an
  abstract spec, and injecting faults into services Verify does not run.

## The agent's loop: fuzzing while it writes the code

The agent calls Verify between edits, the way it runs one focused test,
not as a separate pass at the end or a job in the background. That sets
what Verify must be:

- **One call, no setup.** A command (and the same as a tool over MCP)
  that finds the application's charts and Verify's charts beside them and
  runs. The agent writes charts, never a harness.
- **Fast enough to run after every change.** A default budget of seconds,
  stopping at the first finding. A longer run is a flag.
- **Narrow when asked.** Scoped to the charts, links or promises the
  change touched, so the agent checks what it just wrote.
- **Answers an agent can act on.** A finding names the promise or
  boundary property, the shortest run that breaks it (driver actions and
  network outcomes in order), and the transition and value where it went
  wrong, as text first. The same run opens in the visualization for a
  person.
- **Findings become regressions by themselves.** Each shrunk run is kept
  beside the charts and replayed first on every later call, so a fixed bug
  stays fixed without the agent writing a test for it.
- **Missing pieces are named.** A send to a processor with no world
  processor chart, or a world processor's observation that no monitor
  reads, is reported as a gap, so the agent writes it next instead of
  guessing.

Each episode:

1. starts the application's charts with Verify's charts in one host, on a
   simulated clock;
2. lets the drivers act, each choice drawn through the choice processor;
3. gives every send that crosses the network layer an outcome (below);
4. checks every observation against the monitors and the boundary
   properties;
5. on a finding, shrinks the journal and reports the shortest trace that
   still breaks the same promise for the same cause.

The boundary properties need nothing from the author, so an application
with no monitors still gets them:

- an ask that was accepted and never answered;
- an answer outside the processor's contract;
- a driver waiting on an answer that cannot come;
- an error event (`error.execution`, `error.platform`) reaching a chart.

Sampling is the first strategy: the prototype in this thread ran 300
episodes of the real support stack in 23 s. Guided search, which prefers
choices that reach transitions and monitor states not seen before, comes
when sampling stops finding things.

## The person's view: a living simulation

The visualization runs the simulation as a live system the person can
act in. It needs no metadata: names, structure and causality come from
the charts (`Snapshot.charts`: states, transitions with their events,
data ids) and the trace.

- **Act.** Any driver can be taken over: the person presses Publish as the
  writer, pushes to `main` as another maintainer, or restarts the server as
  the operator. The events a driver's active configuration accepts are its
  buttons. A driver left alone acts by its own chart.
- **Break the world.** Every link the network layer wraps (the phone to
  the server, the server to GitHub, the press to the site) is a control:
  up, down, slow, lossy, duplicating, reordering. These are the same
  outcomes the fuzzer draws, chosen by a person.
- **Control time.** Pause, step one macrostep, run, run fast, jump to the
  next timer. Time is the host's simulated clock.
- **Rewind.** A timeline of the run's choices. Rewinding replays the
  journal to that point (from the nearest host snapshot when one is kept)
  and the person acts differently from there. Two branches can be shown
  side by side when the person asks for a comparison; it is not the main
  way in.
- **Open a finding.** A fuzzer's shrunk trace opens as a run on the
  timeline, so the person (or the agent showing its fix) steps through
  it.

### Cause and effect at four zoom levels

| Level | What it shows | From |
|---|---|---|
| Systems | the applications and the services they use as boxes, the links between them with their state, a promise's monitor as a badge on what it watches | the host's processors and the network layer |
| Actors | actors as lanes, messages as arrows from their causing step, a lost answer as a broken arrow, a timer as a mark | trace spans and their parents, `summary` detail |
| One chart | its states and transitions, the path a step took lit | `SnapshotChart`, `decisions` detail |
| One step | the event's data and the values assigned | `full` detail with `values` |

Every level follows the same causal links, so a finding at the systems
level (Charlie got two copies) leads down to the actor, the transition
and the value that caused it, and a click on a broken link leads up to
every promise it touched.

### Metadata, optional

A file beside the charts tunes the picture and the simulation:

- groups of actors shown as one service, and names for links;
- which variables of a chart matter to people (shown at the actors level);
- layout hints;
- default link behavior and driver populations for the simulation;
- the weights of drivers' choices, so a sampled run resembles real use.

Without it the picture is complete but generic.

## The live view

A running system exports the same OTLP traces (`telemetry` in the host's
options). The visualization reads them through an adapter, with the same
zoom levels and no timeline control over the system: time is real and
nothing can be injected. `traceWatch` raises the detail for one actor,
chart or event for a while, which is how a person zooms in on production
without tracing everything.

Monitors run on the live feed and their verdicts are overlays: a broken
promise on the actor or link it is about, a running count per promise.
Metrics (`host.metrics()`) are overlays too. A monitor that needs event
data needs `values` in the traces, which may be too costly to keep on in
production; open question 4.

Adapters exist for this and for one more case: driving a live system as an
automated tester, where drivers act through the real interface (HTTP, MCP)
with test accounts and the world processor charts run as shadows that
predict each real answer. A prediction that differs is a finding about the
model or the service.

## Verify's charts

### World processors: services that remember

A world processor is a chart that stands where an application's I/O
processor stands, and it carries state. The design depends on that: a
site that remembers what it published is what lets a writer link to a
post that exists and lets a push be refused because `main` moved.
Without state, generated runs mostly prove that requests for things that
do not exist get a 404. A world processor has:

- **state** in its datamodel, checkpointed with the host;
- **outcomes from its state:** its transitions decide the answer and the
  new state. `site.push` answers `pushed` when `main` has not moved since
  `prepare` and `refused` when it has; both are correct answers, and no
  fault was injected. Where a real service may answer either way in the
  same state, the chart asks the choice processor;
- **facts,** its state as drivers' choices read it: the site's slugs, the
  repository's commits, a mailbox's messages. Drivers may read the world
  because the experiment owns it; the application never can;
- **observations** of what people would see: a page goes live, a mail
  arrives, a commit lands. Monitors judge from these and from what
  drivers see, never from the application's records;
- **expiry** as its own delayed sends: a token, a retention window.

The first ones are the stand-ins that exist, rewritten as charts:
`FakeSite` already holds `main`, `files`, `live` and `pending`.

### Drivers: everyone who acts

Drivers are charts that play participants. Each keeps its identity for its
life, takes the IDs the system gives it into its next requests, and makes
its choices through `urn:tinyactors:choose`. Anything that changes the
world is a driver: another maintainer pushing to `main` sends to the
`github` world processor as a person uses GitHub without going through
the application; the writer's second device is a second writer driver.
The operator is a driver whose actions are the host's operations on the
application: restart from a snapshot, rebuild, migrate to a new version.

### The network layer

The network layer wraps every I/O processor of the application's host,
and the links between two applications in one host. For each send it
gives one outcome, chosen by the fuzzer, a person or the scenario:

- delivered, and the world processor answers;
- refused before it acts (`error.communication`);
- the world acts, then the answer is lost;
- answered late, past the sender's own timeout;
- never answered;
- delivered twice;
- answered out of order with another send in flight.

"Acts, then the answer is lost" is only realistic because the world
processor acted: the plugin's tests script exactly this as `"lose"`
(`publication.test.mjs:76-78`), and here it is an outcome of every
request. The core puts `TRACEPARENT` on each send's effect; whether it
survives a failed or late answer, so that the picture still draws the
broken arrow from its cause, is unverified and the first thing to check.

Correct answers the application did not want come from world processors;
failures of the path come from the network layer. The author writes only
the first kind.

### Monitors: promises judged from outside

Monitors are the book's promise charts, keyed by business identity (a
post on a site, a copy for a reader), fed by world processors'
observations and what drivers see. "The site shows the revision the
writer pressed Publish on" reads the site's world state and the writer's
panel, nothing else.

## Running in the application's host

Verify's charts load into the host the application already has, in its
runtime. Its glue then runs in every simulation: support's gateway and the
plugin's `src/` take part, with only their I/O processors replaced by
world processor charts behind the network layer. Code outside the charts
should do only I/O by the projects' own rules (tinyactors-support's
`AGENTS.md`, "Layers"; the plugin's panel "decides nothing"). A decision
that lives in glue where Verify cannot reach it is a finding about the
application.

Two applications under test share one host when they can: the plugin's
charts and the server's charts, with the network layer on the link
between them.

## Determinism

Replay, shrinking and the timeline need a run to follow from its choices.
That holds when every chart reads time only from the host's clock and
randomness only from the choice processor or a seed. Charts on
`"ecmascript"` (QuickJS) are seeded by the host. Charts on a runtime's own
datamodel run in that runtime's engine: 8 of tinyactors-support's 14
charts are on `"node"` (`issue`, `project`, `tracker`, `auth`, ...), and
support's rules forbid `Date` in their modules by convention only. Verify
replays a sample of journals and reports a divergence as a harness error,
so the requirement is checked, not assumed.

## The Obsidian plugin as the first world

- Application charts: the plugin's `login`, `publication` and `updater`;
  the server's `newsroom`, `post` and `press`; with the gateway and the
  plugin's `src/` running as they do.
- World processor charts: `site` (posts accumulate on `main` and go live),
  `github`, the browser login, the vault on each device (notes, the outbox
  in `data.json`, Obsidian Sync between two devices).
- Links: phone to server, desktop to server, server to GitHub, press to
  site.
- Drivers: a writer on a phone and the same writer on a desktop, a second
  maintainer who publishes and pushes, a non-maintainer, an operator who
  restarts the server mid-build, closes and opens Obsidian with an outbox
  entry, and ships a new plugin version.
- Monitors: the post goes live at the revision pressed; Stop leaves the
  site as it was; Unpublish takes it off and keeps the draft; images
  arrive whole; one post's build does not change another; only a
  maintainer changes the site.
- Questions a person would ask in the picture: what happens when I press
  Publish on the phone and lose signal during the upload? What happens
  when someone pushes to `main` while the press builds?

## What it keeps from the model checker

Drivers whose values flow from the answers they get, one choice
processor, one simulation in several modes, and counterexamples as
replayable tinyactors traces. It drops the manifest's stateless list of
answers per processor, which a world processor chart replaces, and leaves
the generic properties about charts (an event dropped in one state while
it can be in flight) to lint and a future exhaustive strategy.

## The book

`tinyactors-verify/book/` is written as if Verify existed. Where it
differs from this proposal, this proposal wins: `t.intercept` becomes the
network layer, processors become world processor charts, the adapter
interface shrinks to live systems, and generators read world facts. The
book is rewritten once a version of this is accepted, with the
visualization as its first chapter.

## Open questions

1. The choice processor in every binding: its type name, its seeded
   implementation, and whether core's command ships it.
2. Trace context through the network layer: whether the core keeps a
   send's trace on a failed, late or duplicated answer, or Verify must
   carry it.
3. Charts on a runtime's own datamodel: whether a binding seeds the
   engine's randomness for them, or Verify relies on the replay check.
4. Monitors on a live system: event data in traces (`values`, sampled) or
   an observation feed the application exports.
5. How fast a rewind is at the size of a real application: the model
   checker measured 10.6 ms a step through snapshot and restore on the
   support issue chart, enough for a person, unmeasured for a timeline
   of thousands of steps.
6. The metadata's format, and whether it lives with the charts or with
   the visualization.
7. A library of common world processor charts (a mailbox, a git remote, a
   static site, an OAuth provider, a blob store), so an author writes only
   what is theirs.
8. Where the visualization runs: a page Verify serves locally, the
   website's kit, or both.
