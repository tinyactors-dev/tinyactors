# Verify: every tinyactors application, simulated, fuzzed and seen

**Status:** Adopted → [tinyactors-verify](../../tinyactors-verify/), whose
[`AGENTS.md`](../../tinyactors-verify/AGENTS.md) is the contract: the world
file, the runtime's messages, the server's protocol, the live modes and the
library. Supersedes [the model checker](model-checking.md), whose TLA+
results and measured costs it keeps by reference. This page describes
Verify as built; the open questions at the end are what is still unknown.
**Touches:** tinyactors-verify (an application and a library: its charts, its
host, its visualization), the core's tracing (used as it is; the send's
type on `scxml.sent` was added for it), tinyactors-support and its
Obsidian plugin (the first worlds), the `using-tinyactors` skill.

Verify turns any tinyactors application into a simulation that an agent
fuzzes and a person explores. An agent building the application calls it
in its loop while it writes the code, after each change as it would run a
focused test, and fixes what it finds before it moves on. It never writes
a fake with scripted faults, a fuzz harness or a shrinker of its own: for
the user there are simply no bugs. A person opens the same simulation in a
visualization, acts in it as any participant, breaks or slows what the
application depends on, and watches cause and effect at the zoom level
they need. The same visualization shows a live system, with its promises
and metrics on top.

## Everything is a chart

The idea rests on one decision: **every part of the verification runtime
is a statechart.** The application is charts. So are the services it
talks to, the people and operators who act, the promises it keeps, the
connections between all of them, the source of every choice, and the
episode that runs it all. Verify's host runs them together.

| Part | Chart | What it does |
|---|---|---|
| The application | its own, as SCXML or a compiled image (`.tai`) | what is under test, unchanged |
| World processors | one per service the application uses | the service, with state: a site that remembers its posts, a repository whose `main` moves |
| Drivers | one per participant | people and operators acting: a writer, a second maintainer, an operator who restarts or upgrades |
| Monitors | one per promise, keyed by business identity | the verdict, from what people and observers see |
| Links | one per connection | the outside world between two parts: up, down, slow, failing, losing answers, duplicating, reordering |
| The chooser | one | the answer to every choice: seeded sampling, a guided search, a person, a replay |
| The episode | one per run | starts the world, runs it to its budget, collects findings, hands a finding to shrinking |

What remains as code is small and generic: the host itself, a **relay**
(one I/O processor that turns a send to any wrapped processor type into
an event for that type's link actor, and the link's answer into
`send.answer()` or `send.fail()`; `@tinyactors/node` `index.d.ts:336-344`,
`:555`), storage for journals and findings, adapters to live systems, and
the visualization's rendering.

This is what makes the parts compose. **From one application's point of
view, another application is just an I/O processor.** The plugin sends
its requests to a processor; in Verify that processor is a link whose far
end is the support server's charts, and the server's answers come back
the same way. For the server, the plugin is equally a processor at the end
of a link. Two applications meet in one host without either knowing, and
the link between them is where the outside world happens to their
traffic.

Four facts of tinyactors make this possible for any application:

1. **Charts are data.** An image holds an application's whole behavior,
   and any host runs it.
2. **Every effect crosses one boundary.** An application reaches the
   outside only through I/O processors and inputs, and time is the
   host's clock. Behind the relay, that boundary is
   charts.
3. **The core records cause and effect.** Every macrostep, transition,
   send and its causing step is in the core's trace, the same in a
   simulation and in production. Since links, the chooser and world
   processors are actors, a lost answer is a step of the link actor in
   that trace, with its cause.
4. **A host is deterministic.** Same images, inputs, clock and seeded
   datamodel give the same trace
   (`tinyactors-core/docs/architecture.md:36`). With every choice made by
   the chooser chart from its seed, a run is replayed from the host's
   inputs: the seed and what a person did.

## Whom it serves, and who pays

- **First: the application developer, usually an agent.** It writes the
  charts, a world processor chart per service the application uses, and
  monitors for the promises the product makes, as the `using-tinyactors`
  skill would ask. Verify fuzzes them in seconds, inside the agent's edit
  and check loop, and hands back each failure as a shrunk, replayable
  run. Today an agent that wants this reinvents it: the stand-ins below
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
  - the command's static answers about an image: `lint`, `path`,
    `graph`, `diff` (`tinyactors-core/docs/cli.md`);
  - OTLP traces in whatever backend the operator runs, which know nothing
    of charts or promises.
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event in production | nothing in the application; the watch mode costs what its tracing detail costs, which `traceConfigure` and `traceWatch` already bound |
  | core | nothing per event; the send's type on `scxml.sent`, so a live trace names the processor a send went to |
  | the bindings | no new API: the relay uses `receive(send)`, `send.answer()`, `send.fail()` and `send.traceparent`, which a binding already offers |
  | the application author | a world processor chart per service, a monitor per promise, a driver per kind of participant, a link chart where two applications meet; optional metadata for the picture |
  | tinyactors-verify | Verify's charts (links, the chooser and its strategies, the episode, shrinking), the relay and storage once per language that embeds them, the application's host, the visualization |

- **Out of scope:** proving a property for every run (exhaustive search is
  a strategy the chooser can add later), refinement against an abstract
  spec, and injecting faults into services Verify does not run.

## Verify's runtime charts

### Links: the outside world as a chart

A link is an actor per connection: the phone to the server, the server to
GitHub, the press to the site, the vault to its disk. It is not only the
network: whatever an application reaches through a processor (a disk, a
database, a model's API, a build tool) is behind a link.

The relay hands each send to its link. The link's state is the
connection's condition, which a person or the scenario sets (up, down,
slow, failing, losing answers, duplicating, reordering), and for each
send it asks the chooser for one outcome its condition allows:

- delivered, and the far end answers;
- refused before the far end acts (`error.communication`);
- the far end acts, then the answer is lost;
- answered late, past the sender's own timeout (a delayed send in the
  link);
- never answered;
- delivered twice;
- answered out of order with another send in flight.

"The far end acts, then the answer is lost" is realistic only because the
far end is a chart with state that really acted: the plugin's tests script
exactly this as `"lose"` (`publication.test.mjs:76-78`), and here it is an
outcome of every send.

The far end is a world processor or another application. Between two
applications the link also states how one side's request becomes the
other side's input and how the answer goes back: which event of which
actor a plugin's `POST /api/news/<slug>/publish` is, and who the caller
is. In production that mapping is the gateway's code (`lib/gateway.mjs`);
in Verify it is the link chart's, and two applications whose mapping
differs from the gateway's are a finding the drive mode catches (below).

Correct answers the application did not want come from world processors;
failures on the way come from links. The author writes only the first
kind; Verify ships the links.

### The chooser: every choice in one place

Every choice is an ask to the chooser actor: which action a driver takes,
which answer a world processor gives where a real service may answer
either way, which outcome a link gives a send, when time moves. The
chooser's chart is the strategy:

| Strategy | How it answers |
|---|---|
| sampling | by weight, from a seed in its datamodel |
| guided | replays a kept journal to a changeable answer, gives another answer there and samples past the journal (`rest`); the search keeps journals that reached a transition no run reached |
| person | passes the question to the visualization and waits; a driver a person has taken over asks here |
| replay | answers from a journal; a question the journal does not hold is a divergence |
| shrinking | not a strategy: shrinking is replay of simplified journals |

Swapping the chooser swaps the mode; nothing else changes. The fuzzer and
the person make the same choices through the same actor.

### The episode and shrinking

An episode chart starts a world (the application's images, world
processors, links, drivers, monitors), advances time, ends at its budget
or at the first finding, and reports. The search runs episodes (the
guided strategy keeps those that reached something new) and on a finding
starts shrinking: replays of the journal with answers simplified to their
question's first option, keeping each simplification while the same
monitor still reports the same finding for the same key. Each episode
is a fresh simulation: a `Host` per system, all on one `SimulatedClock`,
booted in about 20 ms for the Obsidian publication's world. The search and
the shrinking are code (`src/fuzz.mjs`, `src/shrink.mjs`) that runs
episodes; an episode itself is the chart.

### World processors: services that remember

A world processor is a chart at the far end of a link, and it carries
state. The design depends on that: a site that remembers what it
published is what lets a writer link to a post that exists and lets a push
be refused because `main` moved. Without state, generated runs mostly
prove that requests for things that do not exist get a 404. A world
processor has:

- **state** in its datamodel, checkpointed with the host;
- **outcomes from its state:** its transitions decide the answer and the
  new state. `site.push` answers `pushed` when `main` has not moved since
  `prepare` and `refused` when it has; both are correct answers, and no
  fault was injected. Where a real service may answer either way in the
  same state, the chart asks the chooser;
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
life, takes the IDs the system gives it into its next requests, and asks
the chooser for each choice. Anything that changes the world is a driver:
another maintainer pushing to `main` sends to the `github` world processor
as a person uses GitHub without going through the application; the
writer's second device is a second writer driver. The operator is a driver
whose actions are the host's operations on the application: restart from
a snapshot, rebuild, migrate to a new image.

### Monitors: promises judged from outside

Monitors are promise charts, keyed by business identity (a
post on a site, a copy for a reader), fed by world processors'
observations and what drivers see. "The site shows the revision the
writer pressed Publish on" reads the site's world state and the writer's
view, nothing else.

Boundary properties are monitors Verify ships, so an application with
none of its own still gets them:

- an ask that was accepted and never answered;
- an answer outside what the far end may give;
- a driver waiting on an answer that cannot come;
- an error event (`error.execution`, `error.platform`) reaching a chart.

## Two shapes, one set of charts

| | The application | The library |
|---|---|---|
| Host | Verify's own | the embedder's: a test suite's, the application's, production's, or a page's |
| The application comes as | its images | itself, with the code around its charts |
| Verify's charts | all of them | the ones the embedding needs |
| Code | the relay, storage, adapters, rendering | the relay and storage, in the embedder's language |
| Used for | the agent's loop, the visualization, watching and driving a live system | tests in a project's own runner, monitors in production, showing a run in a page |

The charts are the same in both shapes and in every language. Only the
relay and storage are written once per binding that embeds Verify: Node
first, then Python for parity between the bindings.

### The application: Verify's own host

Verify loads an application through a world file (`world.xml`), which
names the application's charts, directory, system manifest or `.tai`
image, the world processors, links, drivers and monitors; no code is
written per application. Verify's runtime charts, the world's charts and
the applications of the world's system run in one `Host`, the world host;
an application of another system (the plugin on a phone, the support
server) runs in a `Host` of its own, so it has its own snapshots and can
crash and restart while the world goes on. All hosts run on one
`SimulatedClock`, or the real one in the live modes, and a send to another
system's address reaches that system's host with its trace context. Every
image keeps one segment number in every host, so a session ID names one
actor everywhere. Verify's own work is actors, so Verify is a tinyactors
application checked like any other, by itself.

Code an application runs around its charts, such as tinyactors-support's
gateway (`lib/gateway.mjs`) or the plugin's `src/`, is not loaded. The
projects' own rules keep it to I/O and translation (tinyactors-support's
`AGENTS.md`, "Layers": the charts decide, the processors only do I/O; the
plugin's panel "decides nothing"), and in Verify the links and world
processors stand where it stood. The drive mode checks that the code
behaves as the link charts say it does.

### The library: Verify in someone else's host

- **A test suite.** One call from the project's own test runner,
  `search(world, { application, episodes, replay, strategy })`, runs a
  seeded search to a budget and returns findings as data, each with the
  chooser's journal. The world file holds the far ends, links and
  monitors. The project runs as itself, in its own host with the code
  around its charts, which `application` starts once per episode.
  Verify's charts run in Verify's host beside it, and the two clocks move
  together, a step at a time. The two hosts need not share a binding: the
  Obsidian plugin's publication runs on `@tinyactors/wasm`, Verify on
  `@tinyactors/node`.
- **The project's network, through a link.** The project adapts its own
  client to one function, `request(type, event, data)`, a send through the
  world's link of that type: it settles when the link delivers the far
  end's answer, rejects when the link refuses, and never settles when the
  link loses or drops it. `observe(data)` tells the monitors what the
  project's code was told. Determinism is shared with the project: code
  that keeps real time or does real I/O diverges, and the replay of a kept
  finding shows it.
- **Findings stay found.** A finding's journal kept beside the project's
  test replays first, in one episode, as `verify fuzz` replays a world's
  kept findings, while the search looks further. tinyactors-support's
  publication test (`obsidian/test/publication-verify.test.mjs`) replaced
  a hand-made stand-in with a scripted late answer this way: with the fix
  removed, the search finds the late-answer bug again, and its kept
  journal fails the test in one episode.
- **A production host, for monitors** (not built). Promise monitors run beside the
  application and report verdicts as metrics, with no trace export, still
  reading only observations people could make. A monitor in the host it
  judges shares its fate, so the watch mode in a separate host stays the
  independent check.
- **A page** (not built). The visualization as a component, running a simulation in
  the page's host (`@tinyactors/wasm` already runs charts in the Obsidian
  plugin) or showing a recorded run.

### Datamodels

Verify's host must offer every datamodel the images declare. Charts on
`"ecmascript"` (QuickJS) run in any host, seeded by it, and all of
Verify's charts are on it. Charts on a runtime's own datamodel need that
runtime: 8 of tinyactors-support's 14 charts are on `"node"` (`issue`,
`project`, `tracker`, `auth`, ...), with logic in modules the host is
given (`lib/charts.mjs`), not compiled into the image. An application's
`modules` attribute in the world file names that module file, and its
host offers its charts both `"ecmascript"` and `"node"`. Verify does not
seed the node engine: `verify fuzz` replays a sample of its episodes and
reports a divergence as a harness error.

## What Verify reads from an image before it runs

The core's command already answers, from an image alone, most of what
Verify would otherwise ask the author for (`tinyactors-core/docs/cli.md`,
"Commands", "Lint", "Path", "Graph", "Diff"):

- **The surface to the outside world.** Every `<send type="...">` names
  the processor it goes to and the event it sends. That is the list of
  links to make and of requests each far end must answer, so a missing
  world processor is reported before a run (`verify: no far end: ...`).
  The types come from `tinyactors disassemble -f json`; a type computed
  with `typeexpr` cannot be read from the image and fails only at run
  time.
- **The inputs only the outside sends.** Lint's `unsent-event` lists the
  events a chart handles that nothing in the image raises or sends to it.
  Drivers or a far end must produce them; one nobody sends is a coverage
  gap.
- **The buttons.** The events each configuration accepts, with SCXML's
  prefix matching, are the drivers' alphabet for the chooser and the
  actions a person can take in the visualization.
- **Targets for search.** `path --to STATE` gives the shortest route to a
  state, from a freestanding analysis layer a tool can call
  (`src/analysis/analysis.h`). The guided chooser aims at what no run has
  reached, and the visualization answers "how would I get here?".
- **The drawing of a chart.** `graph` lays out a chart as SVG or as data,
  so the visualization's chart level has a layout already.
- **What a deploy breaks.** `diff --breaking` between two images says
  which changes break running actors; Verify shows whether that breaks a
  promise.

## What Verify does with images and snapshots

- **A deploy is a driver's action.** The operator driver migrates the
  application from the old image to the new one in the middle of a run,
  with actors waiting on sends and world processors remembering the old
  keys.
- **A finding is a seed and a journal.** A kept finding holds the seed,
  the chooser's answers and a person's inputs, and the SHA-256 of every
  image and of the world file, so a replay knows whether the build
  changed: a changed build that no longer breaks the promise is fixed, an
  unchanged one that replays differently is a harness error. Replaying
  from the seed is cheap enough (about a second for a run of 2,000 steps)
  that no snapshot is kept.
- **A simulation can start from production's state** (not built). A live host's
  snapshot is the same format. Verify loads it, relays its processors to
  links and world processors, and a person asks "what happens if I press
  this now?" against the real state. Unverified for charts on a runtime's
  own datamodel, whose state the snapshot holds under that datamodel's
  label.
- **Verify's charts ship as images** (not yet: they ship as SCXML in
  `tinyactors-verify/charts/`). Links, the chooser, episodes and a
  catalog of common worlds (a mailbox, a git remote, a static site) as a
  set of `.tai` files that run in any binding.

## The agent's loop: fuzzing while it writes the code

The agent calls Verify between edits, the way it runs one focused test,
not as a separate pass at the end or a job in the background. That sets
what Verify must be:

- **One call, no setup.** A command, and the same as a tool over MCP, that
  takes the application's charts or image and the charts beside them and
  runs. The agent writes charts, never a harness.
- **Fast enough to run after every change.** A default budget of seconds,
  stopping at the first finding. A longer run is a flag.
- **Narrow when asked.** Scoped to the charts, links or promises the
  change touched.
- **Answers an agent can act on.** A finding names the promise or
  boundary property, the shortest run that breaks it (driver actions and
  link outcomes in order), and the transition and value where it went
  wrong, as text first. The same run opens in the visualization.
- **Findings become regressions by themselves.** Each shrunk journal is
  kept beside the charts and replayed first on every later call.
- **Missing pieces are named.** From the image: a processor type with no
  far end, an outside-only event nobody sends. From runs: a world
  processor's observation that no monitor reads.

This is `verify fuzz <world>` and, over MCP, `verify mcp`'s one tool.
Sampling is the first strategy: the prototype in this discussion ran 300
episodes of the real support stack in 23 s, and an episode of the
Obsidian publication's world costs about 250 ms. The guided strategy (`search({strategy: 'guided'})`)
keeps the journals that reached a transition, or a pair of consecutive
transitions of one actor, that no earlier episode reached, then replays
one of them to a changeable answer, gives a different answer there and
samples the rest. On the publication's late-answer bug (the chart before
its fix, three publications an episode, the network changing every
second), over 20 seeds each, sampling found the bug in 20 of 20 with a
median of 24 episodes (mean 27.6, worst 85), and guided in 20 of 20 with a
median of 13 (mean 23.3, worst 99): fewer episodes on 10 seeds, more on 3,
the same on 7. The gain is modest and the spread wide, because coverage
sees only Verify's host: the publication's own transitions run in the
project's wasm host, which the library does not trace.

## The person's view: a living simulation

The visualization runs the simulation as a live system the person can act
in. It needs no metadata: names, structure and causality come from the
images and the trace.

- **Act.** Any driver can be taken over: its questions go to the person
  instead of the chooser. The events its active configuration accepts are
  its buttons. A driver left alone acts by its own chart.
- **Break the world.** Every link is a control: up, down, slow, failing,
  losing answers, duplicating, reordering. The person sets the link
  actor's condition; the fuzzer reaches the same outcomes through the
  chooser.
- **Control time.** Pause, step one macrostep, run, run fast, jump to the
  next timer.
- **Rewind.** A timeline of the chooser's answers. Rewinding replays to
  that point and the person acts differently from there. Two branches can
  be shown side by side on request.
- **Open a finding.** A shrunk journal opens as a run on the timeline.

### Cause and effect at four zoom levels

| Level | What it shows | From |
|---|---|---|
| Systems | applications and world processors as boxes, links between them with their condition, a promise's monitor as a badge on what it watches | the link and world processor actors |
| Actors | actors as lanes, messages as arrows from their causing step, a lost answer as a step of the link that ends the arrow, a timer as a mark | trace spans and their parents, `summary` detail |
| One chart | its states and transitions, laid out by `graph`, the path a step took lit | the image, `decisions` detail |
| One step | the event's data and the values assigned | `full` detail with `values` |

Every level follows the same causal links, so a finding at the systems
level (Charlie got two copies) leads down to the actor, the transition
and the value that caused it, and a click on a link leads up to every
promise its outcomes touched.

### Metadata, optional

A file beside the charts tunes the picture and the simulation: groups of
actors shown as one service, names for links, the variables that matter
to people, layout hints, links' default conditions, driver populations,
and the chooser's weights so a sampled run resembles real use. Without it
the picture is complete but generic.

## The live modes

Verify reaches a live system only through adapters, the one place runtime
glue is written per system.

- **Watch** (`verify watch`). Each live host posts its OTLP traces
  (`telemetry` in its host's options, `values: true`) to Verify, which
  reads them as steps of the live systems, causes across systems
  included, and runs the episode, the boundary monitors, the world's
  monitors and observer charts on them: an observer turns the live steps
  into the observations the world's monitors read. The visualization
  shows the same zoom levels with no control over time or links.
  `traceWatch` on the live host raises the detail for one actor, chart or
  event for a while. tinyactors-support sends its traces when
  `OTLP_TRACES_URL` is set, and an HTTP request's `traceparent` header
  continues in the server's actors, so the plugin's steps cause the
  server's.
- **Drive** (`verify drive`). Drivers act on the live system through a
  generic HTTP adapter with a test account per link: an automated tester.
  Verify injects nothing. Each request on a driven link goes both to the
  link, whose far end is the shadow (world processors, the other
  application's charts), and to the live system. The requester hears the
  live answer, and the `shadow` monitor compares the two: a prediction
  that differs is a finding about the model or the system. The shadow can
  start from the live system's state, read from its API before the run.
  This is where the code around an application's charts is checked
  against the charts that stand for it.

## Determinism

Replay, shrinking and the timeline need a run to follow from the
chooser's seed and the person's actions. That holds when every chart
reads time only from the host's clock and randomness only from the
chooser or a seed. Verify's charts and `"ecmascript"` charts do. A
runtime's own datamodel runs in that runtime's engine, and
tinyactors-support forbids `Date` in its modules by convention only. In
the library shape the embedder's code and any unwrapped processor can
diverge too. Verify replays a sample of journals and reports a divergence
as a harness error, so the requirement is checked, not assumed.

## The Obsidian plugin as the first world

- Images: the plugin's (`login`, `publication`, `updater`) and the
  server's (`newsroom`, `post`, `press`, and the charts they reach), in
  one host.
- Links: phone to server and desktop to server (each with the mapping
  from the plugin's requests to the server's events that the gateway does
  today), server to GitHub, press to site, each vault to its disk.
- World processors: `site` (posts accumulate on `main` and go live),
  `github`, the browser login, the vault on each device (notes, the
  outbox in `data.json`, Obsidian Sync between two devices).
- Drivers: a writer on a phone and the same writer on a desktop, a second
  maintainer who publishes and pushes, a non-maintainer, an operator who
  restarts the server mid-build, closes and opens Obsidian with an outbox
  entry, and ships a new plugin version as a new image.
- Monitors: the post goes live at the revision pressed; Stop leaves the
  site as it was; Unpublish takes it off and keeps the draft; images
  arrive whole; one post's build does not change another; only a
  maintainer changes the site.
- Questions a person would ask in the picture: what happens when I press
  Publish on the phone and lose signal during the upload? What happens
  when someone pushes to `main` while the press builds?

## What it keeps from the model checker

Drivers whose values flow from the answers they get, one source of
choices, one simulation in several modes, and counterexamples as
replayable tinyactors runs. It drops the manifest's stateless list of
answers per processor, which world processor charts replace, and leaves
the generic properties about charts (an event dropped in one state while
it can be in flight) to lint and a future exhaustive strategy of the
chooser.

## Open questions

Each question as the sketch asked it, with what the build answered and
what is still open.

1. **The link between two applications.** Answered for the mapping, open
   for deriving it. The link chart is generic: it carries the original
   event and data and decides only the outcome. The mapping from one
   side's requests to the other side's events and callers lives in a
   world processor at the far end, as the Obsidian world's `gateway.scxml`
   maps the plugin's requests to the newsroom's events, the way
   tinyactors-support's `lib/gateway.mjs` does. Drive mode checks it
   against the live gateway. Still open: deriving a first version from the
   images (the sends on one side, the `unsent-event`s on the other).
2. **A fresh application per episode.** Answered: a fresh simulation per
   episode, with a `Host` per system on one `SimulatedClock`, about 20 ms
   to boot. Each image keeps one segment number in every host, so a
   session ID names one actor across hosts; a host that holds only some
   images gets an empty filler chart in the others' segments, a
   workaround for the core retiring a segment whose charts a later one
   replaces (tinyactors:tinyactors:22).
3. **Trace context through the relay.** Answered: yes. The relay continues
   the send's `traceparent` into the link's `link.request`, the link's
   forward and the far end's step continue it, and the answer the relay
   gives back carries the link's step as its cause. A lost answer is the
   link's step, caused by the far end's answer, and the finding's path
   shows it. `send.fail()` takes no trace context
   (tinyactors:tinyactors:20), so the relay tells the trace reader which
   link step failed the send.
4. **Charts on a runtime's own datamodel.** Answered: the world file's
   `modules` gives the application's host the module file (tinyactors-support's
   `lib/charts.mjs`), and the host offers `"node"` beside `"ecmascript"`.
   Verify does not seed that engine; `verify fuzz` replays a sample of its
   episodes and reports a divergence as a harness error.
5. **Monitors on a live system.** Answered for watching: traces with
   `values`, read by observer charts that turn live steps into
   observations for the same monitors a simulation has. Still open:
   monitors embedded in a production host, reporting verdicts as metrics
   without trace export.
6. **How fast a rewind is.** Answered at the Obsidian world's size: a
   rewind replays from the seed and the journal, and a replay to a kept
   finding (about 2,000 steps) takes about a second. Still open: a
   timeline of tens of thousands of steps, where a snapshot per stretch
   might be needed.
7. **The cost of every choice being an ask to an actor.** Answered as a
   cost: an episode of the Obsidian publication's world, three
   publications over a network that changes every 5 s, costs about
   250 ms, most of it the simulated time itself; the chooser's
   macrosteps are not what bounds it.
8. **The metadata's format.** Answered: attributes in the `v:`, `html:`
   and `svg:` namespaces on the world file's elements, given to the
   visualization as `meta`, with the vocabulary in
   `tinyactors-verify/ui/README.md`.
9. **A catalog of common world processor charts.** Open. The Obsidian
   world's `site`, `catalog`, `blobs` and `gateway` are already shared by
   three worlds (Obsidian, support-drive and tinyactors-support's
   publication test), but as files of one world, not as a catalog of
   images.
10. **Verify's charts in the project's host.** New, and open. The library
    runs Verify's charts in Verify's host beside the project's. A project
    on `@tinyactors/node` could load them into its own host instead, with
    one clock and the relay where its processors are; whether that is
    worth a second way to run the library is not known.
