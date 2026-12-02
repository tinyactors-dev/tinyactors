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
  - the system: which actors, which drivers;
  - the environment's contracts: what each I/O processor may answer;
  - bounds.
- **Search:** over the boundary's choices only, with the reductions
  above. A state is the host's state with its effects not yet answered.
- **Properties:** the generic ones first, then the application's own.
- **Output:** the shortest counterexample, as a replayable trace, shrunk.

How the application states its drivers, contracts and properties is
the question of the next section.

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

## Open questions

- A step function in C, or the host API with a cheaper state copy?
- Which generic properties to ship first, and how a user silences one
  that does not apply to them.
- Where the checker lives: `tinyactors check` in core's command, or a
  package of its own.
