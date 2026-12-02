# A model checker for tinyactors systems

Status: **Sketch** (2026-12-02), from a session that tried TLA+ first
and dropped it. Nothing here is decided.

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
  checker ("A language for what the charts do not say").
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
  - the annotations of the charts and the system manifest (next section):
    the system's drivers, the environment's contracts (what each I/O
    processor may answer), the values, the properties and the bounds.
- **Search:** over the boundary's choices only, with the reductions
  above. A state is the host's state with its effects not yet answered.
- **Properties:** the generic ones first, then the application's own.
- **Output:** the shortest counterexample, as a replayable trace, shrunk.

How the application states its drivers, contracts and properties is
the question of the next section.

## A language for what the charts do not say

The charts say what the system does. A checker also needs to know what
the world does, what must hold, and which differences do not matter. The
proposal is to write these as annotations in a namespace of our own,
inside the charts and the system manifest, so the model stays one set of
documents.

### Where annotations can go

- **The runtime does not see them.** Core's compiler ignores attributes
  in another namespace (`tinyactors-core/src/compile/scxml.c:397`) and
  skips elements of another namespace in a chart's structure, as children
  of `<scxml>` or a state (`:454`).
- **It warns on foreign executable content** ("ignoring foreign executable
  content", `:773`). That warning is an error for applications that
  compile with `warningsAsErrors`, as granary and tinyactors-support do.
  So annotations go in structure and attributes, never inside
  `<onentry>` or a `<transition>`'s content.
- **The precedent is there.** copywriter's reference charts already carry
  documentation in another namespace (XHTML, under `h:`;
  `copywriter/spec/reference-statecharts/`).
- **Chart-local facts go in the chart.** A system's facts (which actors,
  which drivers, which contracts, the bounds) go in the `<system>`
  manifest `tinyactors-core`'s command already compiles
  (`tinyactors-core/docs/cli.md:55`).
- **An XML Schema describes the namespace.** sxml, which the website
  already uses to validate its documents against a schema with
  assertions (`website/mise/tasks/test:47`;
  `website/test/invalid/formal-verification.xml` tests one), can check
  the annotations and their references in CI: an annotation that names an
  event no chart handles, or a contract for a processor no chart sends to.

### 1. Contracts: what the world answers

For each I/O processor and each event sent to it, the answers it may
give: an event with its data, a failure, or nothing. tinyactors-support's
catalog, in the 7 lines the TLA+ experiment needed:

```xml
<check:processor type="catalog">
  <check:on event="ledger.append">
    <check:answer event="ledger.written"/>
    <check:fail/>
  </check:on>
</check:processor>
```

What else a contract can say:

- **Answer timing:** before the ack, after it, or after other inputs.
- **Retries and faults:** the vocabulary copywriter's I/O contracts already
  use (`copywriter/spec/io-processors.xml`: `mode`, `retry`, `timeoutMs`,
  `faultCode`, `resultEvent`, a message schema).
- **More than one use.** The same contract makes a stand-in processor:
  - for a test;
  - for property testing;
  - for the MCP server's copies restored from a snapshot, which already
    run with stand-ins for their I/O processors (`tinyactors-napi/AGENTS.md`,
    "The MCP server").

### 2. Drivers: who uses the system, as charts

A driver is an ordinary chart that acts on the system: a virtual user, a
persona, a scheduler, another system's side of a protocol. The manifest
names the drivers and how many of each run (`<check:driver chart="first-timer"
count="2"/>`).

Drivers need one thing SCXML lacks, which is a choice. Transition
selection is deterministic, so "the user may comment, reopen or wait"
must come from outside the chart. The proposal is **one choice
processor**:

```xml
<send type="urn:tinyactors:choose" event="pick">
  <param name="of" expr="['comment', 'reopen', 'wait']"/>
  <param name="weights" expr="[5, 1, 4]"/>
</send>
<!-- answered with `chosen`, its data the option -->
```

It is an ordinary I/O processor, so the runtime needs no extension, and it
has three implementations:

| Mode | The choice processor | Time | Used for |
|---|---|---|---|
| load | seeded, by weight | real | granary's load generator |
| property test | seeded, by weight, then shrunk | simulated | the website's property testing |
| check | every option, as a branch | ordered deadlines | the model checker |

So one persona serves all three uses, and a failure found by load or by
sampling replays exactly in the checker. granary's personas draw their
choices from a random-number generator held in the datamodel
(`loadgen/personas/common.ts:148-168`, `[x, rng] = between(rng, …)`). That
reproduces a run from a seed, but it hides each choice inside data, where
no search can enumerate it. Their think times (`scaled`) are delayed
sends already, so they need nothing new.

### 3. Values: the sequences that occur, not random ones

Most applications do not fail on random strings. They fail on sequences
that occur:

- a report, then a delete;
- an upload that finishes as its issue goes;
- the same webhook delivered twice.

Values work the same way:

- **Catalogues.** A catalogue names the example values of an event's
  data or a spawn's params: a maintainer and a guest; a file under the
  limit and one over it; a commit that contains the fix and one that
  predates it. Drivers choose from it. A schema (XSD) gives each
  catalogue's shape, and the shapes of the contracts' messages.
- **A coverage report the checker gives for free.** The charts' conditions
  over `_event.data` split a request's values into cases: `attach.open`
  depends on maintainer or guest, size limit, file count and quota. The
  checker can report a case no catalogue value reaches ("no
  `attach.open` over the quota was ever generated"), instead of only
  failing or passing.
- **Recorded runs as seeds.** A load run or production records traces
  (granary tests through OTLP traces, its ADR 0007). Their inputs, in
  order, are sequences that occurred. The checker can start from each one
  and explore a bounded neighbourhood around it: one fault, one
  reordering, one duplicate. Those are the states we care about most:
  real use, plus what can go wrong with it.

### 4. Properties: generic first, then the application's

- **Generic properties are on by default.** They follow from the
  semantics:
  - an event dropped in one state while it can be in flight, and handled
    in another;
  - a driver waiting on an answer that cannot come;
  - an actor stuck;
  - an event sent that nothing handles.

  An annotation silences one, with its reason, the way a lint rule is
  silenced:

  ```xml
  <check:allow rule="dropped-in-flight" state="deleting" event="ledger.written"
               because="…"/>
  ```

  A reason that cannot be written is a bug report.
- **Invariants on a state.** An expression in the chart's own datamodel
  that holds while the state is active:
  `<check:invariant expr="stock + held + sold === initial"/>` on
  inventory-sync's SKU.
- **Monitors.** Monitors are charts that watch the system's events and
  end in a final state the manifest names a violation. The website's
  reminder investigation already wrote one
  (`website/examples/reminder-investigation/reminder-property.scxml`).
- **Bounded liveness.** "A driver's ask is answered within the horizon"
  needs no fairness when time is bounded.

### 5. What does not matter

- **The checker derives most of it.** It can work out which data never
  reaches a condition, a target or a location: the TLA+ experiment found
  that 15 of tinyactors-support's 23 helpers only produce data that is
  written or sent. It can also see which actors of one chart are
  interchangeable.
- **An annotation overrides the derivation:** `check:ignore` on a `<data>`
  says the variable does not change what happens, and the checker leaves
  it out of a state's identity.

### 6. Bounds and scenarios

A scenario is a named set of drivers, catalogues and bounds:

- how many actors of each chart;
- how many inputs;
- how many faults;
- the time horizon.

granary's presets (`load:run -- --preset chaos`) are scenarios of this
kind. One scenario runs in all three modes.

### How it fits the checker

Drivers and monitors are charts, contracts make stand-in processors, and
the choice processor is a processor. So a check is one host:

- **in the host:** the application's charts, the drivers and the monitors;
- **its processors:** the stand-ins from the contracts, and the choice
  processor;
- **the search's choices:** what the choice processor answers, what each
  contract answers and when, and when the clock moves.

The world is written in the language the system is written in, and the
whole check runs on core.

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
- **A contract can lie.** A contract is a second statement of what an
  I/O processor does, and it can drift from the processor.
  - A check: record the real processor's answers in tests and load runs,
    and check that each one is an answer its contract allows. Trace
    conformance is the idea from everystate worth keeping.
- **Annotations can sprawl.** Each kind needs a reader in the checker, an
  element in the schema and documentation. The six kinds above are the
  ceiling for a first version. A choice that is not about the world, the
  properties, equivalence or bounds belongs in the chart.

## Open questions

- A step function in C, or the host API with a cheaper state copy?
- The namespace's name and prefix, and whether the system manifest grows
  the `check:` elements or a check document of its own names the
  manifest.
- The choice processor's type name, and whether core's command and every
  binding ship its seeded implementation, so that charts using it run
  anywhere.
- Catalogues: in the chart, beside the schema of the data they fill, or
  in files a manifest names, which sxml can validate on their own?
- How a recorded trace becomes a seed: which spans carry the inputs, and
  whether the snapshot reader's requests or OTLP is the source.
- Which generic properties to ship first, and how a user silences one
  that does not apply to them.
- Where the checker lives: `tinyactors check` in core's command, or a
  package of its own.
