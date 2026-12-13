# A model checker for tinyactors systems

Status: **Dropped** (2026-12-13): superseded by [Verify](verify.md),
which keeps the drivers and the choice processor and replaces the
stateless contracts of processors with stateful world processors. The
TLA+ results and measured costs below stay as its record. Sketched
2026-12-02, from a session that tried TLA+ first and dropped it.

## Whom it serves, and who pays

- **First: the application developer**, who already wrote the model.
  Their charts are the system. Today they can test a chart against the
  runs they thought of (`website/content/guides/testing.xml`) or against
  random runs (`website/examples/property/`). Nothing tells them what
  happens in the runs they did not think of: a reply that arrives while
  the actor is in another state, a write that fails after a delete
  started, an upload that finishes as its issue goes.
- **Then the same developer's load and property tests.** granary's
  personas (charts that use the system as people do) and the website's
  generated runs would share their drivers, values and properties with the
  checker ("A manifest beside the charts").
- **Then the maintainers**, whose example applications make claims of
  the form "whatever happens, …" (`tinyactors-napi/examples/inventory-sync/README.md`)
  that only fixed scenarios check now.
- **What answers them today:**
  - `tinyactors lint` and `tinyactors path` (`tinyactors-core/src/analysis/`) search one chart's
    configurations with no data and no events: any event at any time, every condition true;
  - property testing over generated runs (`website/content/pages/property-testing.xml`);
  - granary's load generator with its invariants and personas (ADR 0071 and 0073 there).
- **Who pays:**
  - a new tool, outside the hot path: no cost per event or per actor at run time;
  - its search, its choice points and its fingerprints;
  - the documentation;
  - the website's claim "there is no model checker" (`website/schema/site.xsd:504`), which changes.

  Core pays nothing unless the checker needs a new call. The likely one is
  a cheap state copy and a canonical fingerprint (below).
- **Out of scope:**
  - checking a design before charts exist;
  - refinement against an abstract spec;
  - liveness under fairness.

  That is what TLA+ is for, and a user who wants it can keep using it.

## The decision this sketch records: not TLA+

We tried TLA+ in earnest. The attempt went in two steps:

1. **A generator** turned charts into one TLA+ module: the W3C
   algorithm for SCXML written once in TLA+ (about 700 lines), each
   chart generated as data, ECMAScript expressions compiled to TLA+.
   everystate (a TLC-compatible checker) checked it.
2. **It passed the W3C IRP suite** through the conformance runner
   (`tinyactors-test`, `--datamodel tla`): 182 pass, 0 fail, 9 optional
   tests skipped. Planted bugs in the semantics failed tests, so the pass
   was not vacuous.
3. **It found two real bugs** in tinyactors-support's `issue` and `upload`
   charts. We had to abstract the helpers (25 lines of TLA+), give the I/O
   processors contracts (7 lines) and write the properties (42 lines).
   Both bugs reproduced on `@tinyactors/node` 0.4.0:
   - **A refused delete strands answers.** `deleting` handles only its own
     ledger answer, so a report written meanwhile is never answered. The
     agent times out, though its change was written.
   - **A file uploaded while its issue is deleted is never deleted.**
     `attachment.added` reaches `deleting` and is dropped, and the
     `issue.deleted` sent afterwards reaches an upload that has ended.

   Control runs with no delete held: 68,106 and 172,247 states, with no
   false alarm.
4. **It cannot validate granary.** Granary's correctness lives in its
   TypeScript outbox and write-ahead log, not in its charts.

Why not TLA+, then:

- **It is a second implementation of SCXML.** We had to pass the W3C
  suite before trusting it, and every change to core would risk drift.
- **Every application pays by hand.** The helpers, the environment and
  the properties are all written by hand. Most of that work restates what
  the charts and the host boundary already say.
- **It is generic.** It knows nothing of actors, so it cannot use
  actor-aware reductions (below). An earlier run of all seven requests
  together found a counterexample after 965,699 states; once that
  property was corrected, the run never finished. Its two halves took
  9 s and 20 s.
- **Its counterexamples are in TLA+'s terms.** Each one had to be turned
  into a replay by hand.

What TLA+ does better stays true: designs before code, refinement,
liveness. The experiment's code is not kept. This document holds its
results.

## Why a checker of our own can say more

The algebra is closed. SCXML's semantics are fixed, and a tinyactors
system meets the world only at the host's boundary:

- **Core is deterministic.** Same image, inputs, clock and datamodel give
  the same trace (`tinyactors-core/docs/architecture.md:36`).
- **Inside a host, core decides who runs.** There is a FIFO run queue
  with a quantum per actor (`tinyactors-core/src/system/schedule.c:304-318`),
  and segments take turns (`src/host/host.c:2233-2250`).
- **So every choice is at the boundary:** which input comes next; when
  and how each effect is answered or failed, before or after the ack;
  when the clock moves; invokes, terminate, hibernate, migrate.

A checker that knows this can do what a generic one cannot:

1. **Properties nobody writes.** Both bugs above have one shape: an
   actor discards, in some state, an event it handles in another, while
   that event can be in flight. The same goes for:
   - a request taken and never answered;
   - an actor that can get stuck;
   - an event sent that nothing handles in the reachable states;
   - a timer no exit path cancels.

   These follow from the semantics alone, so they need no spec.
   `tinyactors lint` already finds some of them statically, with no data.
2. **The runtime's own semantics.** The checker runs the image, through
   core or a step function of core's, so there is nothing to keep
   conformant.
3. **Actor-aware reductions:**
   - macrosteps are atomic;
   - steps of different actors commute unless they meet at a mailbox or a
     processor operation (partial-order reduction);
   - actors of one chart with equal data are interchangeable (symmetry);
   - an actor is offered only the events its configuration handles;
   - only the data that reaches a condition, a target or a location
     counts towards a state's identity.
4. **Counterexamples as tinyactors traces:** inputs, effect answers and
   clock moves that replay on a host as a regression test.
5. **tinyactors' own hazards:** migration to a new version in the middle
   of a protocol, hibernation and wake, snapshot and restore.

It is still bounded, as TLC is: data is ECMAScript, actors are made
without bound, and the environment is open. The gain is relevance and
zero specification, not completeness.

## The checker's shape

- **Input:**
  - the image;
  - the manifest beside the charts (next section): the messages in and
    out with their schemas, the drivers, the properties and the bounds.
- **Search:** over the boundary's choices only, with the reductions
  above. A state is the host's state with its effects not yet answered.
- **Properties:** the generic ones first, then the application's own.
- **Output:** the shortest counterexample, as a replayable trace, shrunk.

How the application states its drivers, contracts and properties is
the question of the next section.

## A manifest beside the charts

The charts say what the system does, and they stay as they are: nothing
about testing goes into them. What a check needs besides them goes into a
**manifest** beside the charts:

- the messages that cross the system's boundary, with their schemas;
- the **drivers**, charts that produce the sequences of messages real use
  produces.

One manifest serves the checker, property tests and load runs.

### Messages in and out

- **Messages in:** the events the outside may send to which actors.
  - Each is asked (the sender waits, with a timeout) or only sent.
  - Each has a schema for its data, and the schemas of the answers an ask
    may get.
- **Messages out:** for each I/O processor and each event sent to it, the
  answers it may give: an event with its data's schema, a failure, or
  nothing.

tinyactors-support's, in part:

```xml
<manifest xmlns="https://www.tinyactors.dev/ns/manifest" system="support">
  <in to="tracker" ask="report" timeout="10s" data="report" answers="filed counted fixed regressed refused failed"/>
  <in to="tracker" ask="issue.delete" timeout="10s" data="delete" answers="deleted refused failed"/>
  <in to="upload.*" ask="upload.begin" timeout="10s" data="begin" answers="upload.go refused"/>
  <in to="upload.*" send="received upload.aborted"/>

  <out type="catalog" event="ledger.append">
    <answer event="ledger.written"/>
    <fail/>
  </out>
  <out type="github" event="compare">
    <answer event="compared" data="comparison"/>
    <answer event="github.unavailable"/>
  </out>
  <out type="blobs" event="blob.delete"><answer event="blob.deleted"/></out>
  ...
</manifest>
```

- **What the checker gets from it.** It knows which answer each accepted
  ask owes, so "a request accepted and never answered" is checkable without
  touching a chart. It knows the choices the world has at each send to a
  processor.
- **What the schemas give.** They check every message a run produces in
  either direction, so a test fails on a malformed answer, not only on a
  wrong state.
- **What else is generated from the manifest:**
  - stand-in processors for tests;
  - stand-ins for the MCP server's copies restored from a snapshot, which
    already run with stand-ins for their I/O processors
    (`tinyactors-napi/AGENTS.md`, "The MCP server").
- **A precedent.** copywriter's I/O contracts are this kind of document,
  with an XML Schema for their messages (`copywriter/spec/io-processors.xml`,
  `io-messages.xsd`).
- **What stays out.** How the application exposes the entry points (MCP
  tools, an HTTP upload) is the application's code, not the manifest's. It
  matters only to a load run against the real deployment, which maps
  messages to that transport.

### Drivers: sequences that occur

A driver is a chart that acts as one participant in real use: an agent
that reports an issue, a maintainer, an uploading client, a repository
receiving pushes.

- **Drivers are ordinary charts.** They send the manifest's messages in,
  receive the answers, and decide what to do next.
- **They are not the application's charts.** They live with the manifest.

**What matters is how values flow, not which values.** In real use,
events depend on one another, and a driver carries that dependence in its
own datamodel:

- **Identity is fixed for a driver's life.** The agent that reports an
  issue is the caller of everything it does next: its report, its
  attachment, its follow-up. A driver takes its identity at spawn and puts
  it in every message. A random caller per message would make sequences no
  one produces, such as a stranger attaching to an issue whose reporter
  never returns.
- **Answers feed the next requests.** The issue's identifier from
  `filed`, the upload's identifier and key from `upload.opened` and
  `upload.go`, a `sendid`: a driver keeps what the system gave it and uses
  it in its next messages. That is where most of the interesting states
  come from. The bugs found in tinyactors-support needed an upload of the
  issue just filed, and a delete of that issue, not of any issue.
- **Participants meet through shared things.** A maintainer acts on issues
  some reporter filed. Drivers find them as real participants do: by
  asking the system (`projects.list`, `project.get`), or through a
  coordinator chart that hands out what the drivers made. granary's load
  generator has one already: its scenario actor spawns the personas on a
  plan (`loadgen/actors/scenario.ts`, its ADR 0072).
- **Values from outside the system:**
  - **Identities and starting data come from a small pool:** a maintainer,
    a guest, a caller over quota.
  - **Text comes from recorded runs, where it matters at all.** It is
    taken from the traces of load runs or production (granary tests
    through OTLP traces, its ADR 0007).
  - **The rest is propagated, not generated.**

This is also what keeps the state space to the states we care about. The
checker does not combine every value with every message. It follows the
sequences the drivers produce, and it branches only where a participant
or the world has a real choice.

**Choices.** SCXML selects transitions deterministically, so a driver's
"comment, attach, or leave" needs a choice from outside. The proposal is
**one choice processor**, an ordinary I/O processor (so the runtime needs
no extension):

```xml
<send type="urn:tinyactors:choose" event="pick">
  <param name="of" expr="['leave', 'attach', 'report-again']"/>
  <param name="weights" expr="[5, 2, 1]"/>
</send>
<!-- answered with `chosen`, its data the option -->
```

Think times are delayed sends, as in granary's personas today. The same
drivers then run in three modes:

| Mode | The choice processor | Time | Used for |
|---|---|---|---|
| load | seeded, by weight | real | granary's load generator |
| property test | seeded, by weight, then shrunk | simulated | the website's property testing |
| check | every option, as a branch | ordered deadlines | the model checker |

A failure found under load or by sampling replays exactly in the checker.

- **What granary's personas would change.** They draw their choices from
  a random-number generator held in the datamodel
  (`loadgen/personas/common.ts:148-168`, `[x, rng] = between(rng, …)`).
  That reproduces a run from a seed, but hides each choice inside data,
  where no search can enumerate it. Moving the choices to the choice
  processor is the change granary's personas would need. Their think
  times (`scaled`) are delayed sends already.

### Properties

All of them live in the manifest. None goes in a chart.

- **Generic properties, on by default.** They follow from the semantics
  and the messages in and out:
  - an ask the system accepted and never answered;
  - an event an actor drops in one state while it can be in flight, and
    handles in another;
  - a driver waiting on an answer that cannot come;
  - an actor stuck;
  - a message that breaks its schema.

  An exception is written in the manifest with its reason, the way a lint
  rule is silenced. A reason that cannot be written is a bug report.
- **Resources:** a pair of messages that acquire and release something,
  such as an upload's `upload.go` and its `blob.delete`. The checker
  reports a resource still held when the actors that could release it
  have ended.
- **Monitors:** charts in the manifest that watch the system's messages
  and end in a final state that marks a violation, as the website's
  reminder investigation does
  (`website/examples/reminder-investigation/reminder-property.scxml`).
- **Invariants over an actor's data:** an expression the checker
  evaluates in that actor's datamodel after each of its macrosteps. It is
  named in the manifest by chart and expression, so the chart is not
  touched.

### Scenarios and bounds

A scenario is a named set of drivers, their counts, the pool they draw
identities from, and bounds: the number of faults, a time horizon, the
number of actors. One scenario runs in all three modes. granary's presets
(`load:run -- --preset chaos`) are scenarios of this kind.

### How it fits the checker

- **In the host:** the application's charts, the drivers and the monitors.
- **Its processors:** stand-ins generated from the messages out, and the
  choice processor.
- **The search's choices:**
  - what the choice processor answers;
  - what each processor answers, and when;
  - when the clock moves.
- **Reductions it can use:** what does not matter to the next step is
  mostly derived (data that never reaches a condition, a target or a
  location; actors of one chart with equal data). Overrides, if ever
  needed, go in the manifest too.

The world is written in the language the system is written in, beside
it, not in it.

## What it costs, measured and not

- **The public API is too slow for the search.** A spike on the
  tinyactors-support issue chart restored a snapshot, gave one input, ran
  it and hashed the result. That took 10.6 ms per step on quickjs and
  54 ms on the Node native datamodel, against about 0.5 ms per state for
  the TLA+ model.
- **The bytes are wasteful.** A snapshot is 390 KB for five actors,
  mostly reserved capacity.
- **A step function in C could be fast, but that is unverified.** The
  region is relocatable by `memcpy` (`tinyactors-core/AGENTS.md:83-85`),
  so copying a region sized for the system is cheap. Restoring the
  datamodel's heap may dominate. A spike settles it.
- **Snapshot bytes are deterministic but not canonical.** Two paths to
  the same state differ in run counters, sequence numbers, table
  generations and free-list placement (`src/system/system_internal.h:161-177`).
  A fingerprint needs a canonical projection, for example from the
  snapshot reader (`tinyactors-core/docs/snapshot-requests.md`).
- **Only quickjs with a seed and the host's clock is deterministic.**
  The Node and Python native datamodels run in the application's engine
  (`Math.random`, `Date`), so they cannot be checked.
- **One schedule per configuration.** A property that holds under one
  binding's budget can fail under another's. The quantum and the budget
  may have to be choices too.
- **The manifest can drift from the code.** The messages out are a second
  statement of what an I/O processor does, and they can drift from the
  processor.
  - A check: record the real processor's answers in tests and load runs,
    and check that each one is an answer its contract allows. Trace
    conformance is the idea from everystate worth keeping.
- **The manifest can sprawl.** Each kind of element needs a reader in the
  checker, an element in the schema and documentation. Messages, drivers,
  properties and scenarios are the ceiling for a first version.

## Open questions

- A step function in C, or the host API with a cheaper state copy?
- The manifest's relation to the `<system>` manifest core's command
  compiles: one document, or the manifest names the system.
- The schema language for event data, which is JSON-like values, not XML.
  No new dependency for it (sxml is not one, decided 2026-12-02): either
  the checker validates the manifest and a small schema vocabulary of our
  own itself, reading XML with the reader core's tools already have
  (txml), and reports errors at their line as the compiler does; or the
  first version has no message schemas, and the drivers' messages are
  their own test.
- The choice processor's type name, and whether core's command and every
  binding ship its seeded implementation, so that charts using it run
  anywhere.
- How drivers share what they made: through the system's own queries
  only, or also through a coordinator chart (granary's scenario actor).
- How a recorded trace becomes a seed: which spans carry the inputs, and
  whether the snapshot reader's requests or OTLP is the source.
- Which generic properties to ship first, and how a user silences one
  that does not apply to them.
- Where the checker lives: `tinyactors check` in core's command, or a
  package of its own.
