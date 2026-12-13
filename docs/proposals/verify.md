# Verify: every tinyactors application, simulated, fuzzed and seen

**Status:** Sketch (2026-12-13). Supersedes [the model checker](model-checking.md),
whose TLA+ results and measured costs it keeps by reference. Nothing here is decided.
**Touches:** tinyactors-verify (an application and a library: its host, its visualization,
its book), the core's tracing (trace context through failed and late
sends, unverified), tinyactors-support and its Obsidian plugin (the first
worlds), the `using-tinyactors` skill.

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

Verify comes in two shapes built from the same parts. **The application**
is its own tinyactors host: it loads the application's charts, as SCXML
or as a compiled image (`.tai`), beside charts of its own, and nothing of
the application's runtime comes with them. **The library** gives those
parts to someone else's host: a test suite, the application's own host,
a production host that runs monitors, a page that shows a run. Four facts
make this work for any application:

1. **Charts are data.** An image holds the application's whole behavior,
   and any host runs it. Verify's own parts are charts too: models of the
   services the application uses (world processors), the people and
   operators who act (drivers), and the promises it keeps (monitors).
2. **Every effect crosses one boundary.** An application reaches the
   outside only through I/O processors and inputs (ADR 0014, ADR 0017),
   and time is the host's clock. Verify wraps the I/O processors the
   application sends to, so Verify decides what the outside world does
   with each send.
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
  trace. Today an agent that wants this reinvents it: the stand-ins below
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
  | core | trace context kept through a failed, late or duplicated send (unverified whether it already is); nothing else known |
  | the bindings | no new API: the choice processor and the boundary layer are I/O processors, built on what a binding already offers (`receive(send)`, `send.answer()`, `send.fail()`, `@tinyactors/node` `index.d.ts:336-344`, `:555`) |
  | the application author | a world processor chart per service, a monitor per promise, a driver per kind of participant; optional metadata for the picture |
  | tinyactors-verify | the library (the boundary layer, the choice processor, the observation feed, the journal, replay, shrinking, the visualization component), once per language whose binding embeds it; the application, a host around the library with adapters to live systems |

- **Out of scope:** proving a property for every run (exhaustive search can
  come back as a strategy over the same simulation), refinement against an
  abstract spec, and injecting faults into services Verify does not run.

## Two shapes, one set of parts

| | The application | The library |
|---|---|---|
| Host | Verify's own | the embedder's: a test suite's, the application's, production's, or none (a page) |
| The application comes as | its images, nothing of its runtime | itself, with its glue code |
| Runs the code outside the charts | no | yes, when embedded in the application's own host |
| Determinism | Verify's: it owns every processor and the clock | the embedder's: a processor Verify does not wrap does real I/O |
| Used for | the agent's loop, the visualization, watching and driving a live system | tests, fuzzing with the glue in, monitors in production, showing a run in a page |

The application is a thin host around the library: the boundary layer,
the choice processor, the journal and the shrinker exist once.

## The application: Verify's own host

Verify's host holds:

- **the application's images,** one segment each; two applications that
  talk to each other (the Obsidian plugin and the support server) are two
  images in one host. Where glue translates between them (the plugin
  sends HTTP requests, the gateway turns them into the server's events),
  the translation has to be a chart of its own for the two to meet here
  (open question 8); otherwise the library shape runs the glue;
- **Verify's charts:** world processors, drivers, monitors;
- **Verify's I/O processors:** the boundary layer around every processor
  type the application's images send to, the choice processor
  (`urn:tinyactors:choose`) the drivers and world processors ask, the
  observation feed monitors read, and the adapters that reach a live
  system;
- **a simulated clock,** or the real one in the live modes.

Verify's own work can be actors too: an episode, a search, the state of a
link the person has broken, the timeline. Verify is then a tinyactors
application that is checked like any other.

### What stays outside

Only charts come into Verify's host. Code an application runs around its
charts, such as tinyactors-support's gateway (`lib/gateway.mjs`) or the
plugin's `src/`, is not simulated there. The projects' own rules keep it
to I/O (tinyactors-support's `AGENTS.md`, "Layers": the charts decide, the
processors only do I/O; the plugin's panel "decides nothing"), and I/O is
what world processors replace. Such code runs in two other places: the
library embedded in the application's own host (below), and the drive
mode against a live system.

### Datamodels

Verify's host must offer every datamodel the images declare. Charts on
`"ecmascript"` (QuickJS) run in any host, seeded by it. Charts on a
runtime's own datamodel need that runtime: 8 of tinyactors-support's 14
charts are on `"node"` (`issue`, `project`, `tracker`, `auth`, ...), with
logic in modules the host is given (`lib/charts.mjs`). A Verify built on
Node can offer `"node"`; whether an image carries what such a chart needs
to run elsewhere is unverified (open question 3).

## The library: Verify in someone else's host

The library is the same parts, given to a host Verify does not own. Four
embeddings:

- **A test suite.** One call takes images or charts, Verify's charts and a
  budget, and returns findings as data; the test fails on one. It replaces
  hand-made stand-ins with scripted faults (`FakeSite`'s counters, the
  plugin's `standIn` scripts) with world processor charts and the
  boundary layer. Its host can be the embedder's own `Host` on a
  `SimulatedClock`, so a project keeps its test runner.
- **The application's own host.** The boundary layer and the choice
  processor wrap the application's I/O processors where it configures
  them, and world processor charts answer in place of the real services.
  The application runs as itself, so its glue code runs too: the gateway
  turns a call into the charts' events, the plugin's `src/` prepares a
  note. Drivers reach it through its own entry points, by an adapter the
  embedder gives, as `tinyactors-support/test/stack.mjs`'s `tool()` and
  `signIn()` are today. The price is determinism. Verify replays only what
  it controls: a processor left unwrapped does real I/O, and glue that
  keeps real time breaks replay too (the support host's `request` waits
  with `AbortSignal.timeout`, `lib/host.mjs:115`). The image says which
  processor types the charts send to, so Verify names the unwrapped ones
  before the first run; the replay check finds the rest.
- **A production host, for monitors.** Promise monitors are charts, so
  they can run beside the application and report verdicts as metrics,
  with no trace export. They still read only observations people could
  make. A monitor in the host it judges shares that host's fate: a crash
  that loses a promise loses its monitor too. The application's watch
  mode, in a separate host, stays the independent check.
- **A page.** The visualization as a component that takes a trace stream,
  or a snapshot and a journal, and shows the four zoom levels: in docs,
  a dashboard, the website's examples. A page that runs a simulation
  embeds a host too (`@tinyactors/wasm` already runs charts in the
  Obsidian plugin).

The library's I/O processors are code in the binding's language, so the
library exists once per language that embeds it: Node first, then Python
for parity between the bindings. Its charts are the same in every
language.

## What Verify reads from an image before it runs

The core's command already answers, from an image alone, most of what
Verify would otherwise ask the author for (`tinyactors-core/docs/cli.md`,
"Commands", "Lint", "Path", "Graph", "Diff"):

- **The surface to the outside world.** Every `<send type="...">` names
  the I/O processor it goes to and the event it sends (`transitions`,
  `events`, `disassemble`). That is the list of processors to wrap and of
  requests each world processor chart must answer, so a missing one is
  reported before a run. Unverified: how directly a send's `type` comes
  out of `events` or `transitions` rather than `disassemble`.
- **The inputs only the outside sends.** Lint's `unsent-event` lists the
  events a chart handles that nothing in the image raises or sends to it.
  Drivers must produce them; one no driver sends is a coverage gap.
- **The buttons.** The events each configuration accepts, with SCXML's
  prefix matching (`states`, `transitions`), are the fuzzer's input
  alphabet and the actions a person can take in the visualization.
- **Targets for search.** `path --to STATE` gives the shortest route to a
  state, and the analysis is a freestanding layer a tool can call
  (`src/analysis/analysis.h`). The fuzzer aims at what no run has reached,
  and the visualization answers "how would I get here?".
- **The drawing of a chart.** `graph` lays out a chart as SVG or as data
  (boxes with their rectangles, edges with their routes), so the
  visualization's chart level has a layout already.
- **What a deploy breaks.** `diff --breaking` between two images says which
  changes break running actors; Verify then shows whether that breaks a
  promise (below).

## What Verify does with images and snapshots

- **A deploy is a driver's action.** The operator driver migrates the
  application from the old image to the new one in the middle of a run.
  Actors waiting on a send, a retry pending, a world processor that
  remembers the old keys: the case `book/guides/recovery.md` describes
  becomes one action among others.
- **A finding is a snapshot and a journal.** A snapshot pack carries every
  live segment's image, the host's time and its regions; with the journal
  of choices it reproduces the run. The image's hash pins the build, so a
  replay refuses another one. `tinyactors actors` reads a finding without
  Verify.
- **A simulation can start from production's state.** A live host's
  snapshot is the same format. Verify loads it, puts world processors where
  the real processors were, and a person asks "what happens if I press this
  now?" against the real state. Unverified for charts on a runtime's own
  datamodel, whose state the snapshot holds under that datamodel's label.
- **Verify's charts ship as images too.** World processors, drivers and
  monitors compile to `.tai`, so a catalog of common worlds (a mailbox, a
  git remote, a static site) is a set of images.

## The agent's loop: fuzzing while it writes the code

The agent calls Verify between edits, the way it runs one focused test,
not as a separate pass at the end or a job in the background. That sets
what Verify must be:

- **One call, no setup.** A command, and the same as a tool over MCP, that
  takes the application's charts or image and Verify's charts beside them
  and runs. The agent writes charts, never a harness. In the application
  shape no application process starts, which is part of what makes it
  fast; when the change is in glue code, the same call through the
  library runs the application's own host instead.
- **Fast enough to run after every change.** A default budget of seconds,
  stopping at the first finding. A longer run is a flag.
- **Narrow when asked.** Scoped to the charts, processors or promises the
  change touched, so the agent checks what it just wrote.
- **Answers an agent can act on.** A finding names the promise or
  boundary property, the shortest run that breaks it (driver actions and
  outside outcomes in order), and the transition and value where it went
  wrong, as text first. The same run opens in the visualization for a
  person.
- **Findings become regressions by themselves.** Each shrunk run is kept
  beside the charts and replayed first on every later call, so a fixed bug
  stays fixed without the agent writing a test for it.
- **Missing pieces are named.** From the image: a processor type with no
  world processor chart, an outside-only event no driver sends. From runs:
  a world processor's observation that no monitor reads.

Each episode:

1. loads the images and Verify's charts into a fresh host on a simulated
   clock (or restores a snapshot of that start);
2. lets the drivers act, each choice drawn through the choice processor;
3. gives every send that crosses the boundary layer an outcome (below);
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

Sampling is the first strategy: the prototype in this discussion ran 300
episodes of the real support stack in 23 s. Guided search, which prefers
choices that reach transitions and monitor states not seen before, and
search aimed by `path`, come when sampling stops finding things.

## The person's view: a living simulation

The visualization runs the simulation as a live system the person can
act in. It needs no metadata: names, structure and causality come from
the images and the trace.

- **Act.** Any driver can be taken over: the person presses Publish as the
  writer, pushes to `main` as another maintainer, or restarts or upgrades
  the server as the operator. The events a driver's active configuration
  accepts are its buttons. A driver left alone acts by its own chart.
- **Break the world.** Every processor the boundary layer wraps (the phone
  to the server, the server to GitHub, the press to the site, the disk) is
  a control: up, down, slow, failing, losing answers, duplicating,
  reordering. These are the same outcomes the fuzzer draws, chosen by a
  person.
- **Control time.** Pause, step one macrostep, run, run fast, jump to the
  next timer. Time is the host's simulated clock.
- **Rewind.** A timeline of the run's choices. Rewinding replays the
  journal to that point (from the nearest snapshot when one is kept) and
  the person acts differently from there. Two branches can be shown side
  by side when the person asks for a comparison; it is not the main way
  in.
- **Open a finding.** A fuzzer's shrunk trace opens as a run on the
  timeline, so the person (or the agent showing its fix) steps through
  it.

### Cause and effect at four zoom levels

| Level | What it shows | From |
|---|---|---|
| Systems | the applications and the services they use as boxes, the boundary between them with its state, a promise's monitor as a badge on what it watches | the images' processor types and the boundary layer |
| Actors | actors as lanes, messages as arrows from their causing step, a lost answer as a broken arrow, a timer as a mark | trace spans and their parents, `summary` detail |
| One chart | its states and transitions, laid out by `graph`, the path a step took lit | the image, `decisions` detail |
| One step | the event's data and the values assigned | `full` detail with `values` |

Every level follows the same causal links, so a finding at the systems
level (Charlie got two copies) leads down to the actor, the transition
and the value that caused it, and a click on a broken connection leads up
to every promise it touched.

### Metadata, optional

A file beside the charts tunes the picture and the simulation:

- groups of actors shown as one service, and names for connections;
- which variables of a chart matter to people (shown at the actors level);
- layout hints;
- default outside behavior and driver populations for the simulation;
- the weights of drivers' choices, so a sampled run resembles real use.

Without it the picture is complete but generic.

## The live modes

Verify's host reaches a live system only through its own I/O processors,
the adapters. There are two live modes.

- **Watch.** The live system exports OTLP traces (`telemetry` in its
  host's options); an adapter feeds them to Verify's host. The
  visualization shows the same zoom levels with no control over time or
  the outside. `traceWatch` on the live host raises the detail for one
  actor, chart or event for a while, which is how a person zooms in on
  production without tracing everything. Monitors run on the feed, their
  verdicts and the host's metrics as overlays. A monitor that needs event
  data needs `values` in the traces, which may cost too much in
  production (open question 4); monitors embedded by the library in the
  production host need no export, at the cost of independence.
- **Drive.** Drivers act on the live system through adapters to its real
  interface (HTTP, MCP) with test accounts: an automated tester. Verify
  injects nothing; world processor charts run as shadows that predict each
  real answer, and a prediction that differs is a finding about the model
  or the service. This is also where the application's code outside its
  charts runs.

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
its choices through the choice processor. Anything that changes the world
is a driver: another maintainer pushing to `main` sends to the `github`
world processor as a person uses GitHub without going through the
application; the writer's second device is a second writer driver. The
operator is a driver whose actions are the host's operations on the
application: restart from a snapshot, rebuild, migrate to a new image.

### The boundary layer: what the outside world does

The boundary layer wraps every I/O processor the application sends to:
the network, but also a disk, a database, a model's API, a build tool,
whatever the application reaches through a processor. For each send it
gives one outcome, chosen by the fuzzer, a person or a fixed scenario:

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
failures on the way come from the boundary layer. The author writes only
the first kind.

### Monitors: promises judged from outside

Monitors are the book's promise charts, keyed by business identity (a
post on a site, a copy for a reader), fed by world processors'
observations and what drivers see. "The site shows the revision the
writer pressed Publish on" reads the site's world state and the writer's
panel, nothing else.

## Determinism

Replay, shrinking and the timeline need a run to follow from its choices.
That holds when every chart reads time only from the host's clock and
randomness only from the choice processor or a seed. Verify's host seeds
`"ecmascript"`. A runtime's own datamodel runs in that runtime's engine,
and tinyactors-support forbids `Date` in its modules by convention only.
In the library shape the embedder's glue and any unwrapped processor are
also sources of divergence. Verify replays a sample of journals and
reports a divergence as a harness error, so the requirement is checked,
not assumed.

## The Obsidian plugin as the first world

- Images: the plugin's (`login`, `publication`, `updater`) and the
  server's news charts (`newsroom`, `post`, `press`), in one host.
- World processor charts: `site` (posts accumulate on `main` and go live),
  `github`, the browser login, the vault on each device (notes, the outbox
  in `data.json`, Obsidian Sync between two devices).
- The boundary layer on: phone to server, desktop to server, server to
  GitHub, press to site, the vault's disk.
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

In the application shape the plugin's `src/` (preparing a note, the
panel) and the server's gateway are not in this world, and the link from
the plugin's HTTP requests to the server's events needs the translation
chart of open question 8. The library shape avoids both: embedded in the
support server's own host, with the plugin's charts beside it and drivers
entering through the gateway as `test/stack.mjs` does, it runs them as
they are. The drive mode exercises them against a running server.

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
boundary layer, processors become world processor charts, the adapter
interface shrinks to the live modes and the library's entry points into
an embedder's application, and generators read world facts. The
book is rewritten once a version of this is accepted, with the
visualization as its first chapter.

## Open questions

1. Which binding Verify's host runs on: Node first (the visualization is
   a web page, the first applications are Node), or core's command
   (`tinyactors run` serves any image over JSON-RPC, with quickjs only).
2. Trace context through the boundary layer: whether the core keeps a
   send's trace on a failed, late or duplicated answer, or Verify must
   carry it.
3. Charts on a runtime's own datamodel: what Verify's host needs to run
   them (the modules a `"node"` chart calls are given to the host, not
   compiled into the image, in tinyactors-support), and whether Verify
   seeds that engine's randomness or relies on the replay check.
4. Monitors on a live system: event data in traces (`values`, sampled) or
   an observation feed the application exports.
5. How fast a rewind is at the size of a real application: the model
   checker measured 10.6 ms a step through snapshot and restore on the
   support issue chart, enough for a person, unmeasured for a timeline
   of thousands of steps.
6. The metadata's format, and whether it lives with the charts or with
   Verify.
7. A catalog of common world processor charts (a mailbox, a git remote, a
   static site, an OAuth provider, a blob store), shipped as images, so an
   author writes only what is theirs.
8. Two applications in Verify's own host whose glue translates between
   them: whether the translation is written as a chart, Verify offers
   a generic one (HTTP routes to events), or such pairs run only in the
   library shape.
