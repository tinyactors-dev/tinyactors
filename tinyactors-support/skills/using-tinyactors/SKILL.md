---
name: using-tinyactors
description: How to build an application with tinyactors (statecharts as actors, written in SCXML, run by @tinyactors/node, @tinyactors/wasm or the tinyactors Python package). Use it whenever you add tinyactors to a project, write or change an SCXML chart, design which actors an application has and how they talk, decide where data lives and what survives a restart or an upgrade, wire I/O processors, services or other systems, test charts on a simulated clock, or meet tinyactors' words (host, system, segment, image, session, effect, I/O processor, transport, hibernation, migration, snapshot, Spawner, collection actor) - even when the user only says "statechart", "actor", "SCXML" or names one of the packages.
---

# Using tinyactors

tinyactors runs statecharts as actors. A **chart** is an SCXML document; each
running chart is an **actor** with its own variables and a queue of events.
A **host** runs many actors in one block of memory and does no I/O: an
actor's `<send>` reaches your code, which does the I/O and answers with an
event. Packages: `@tinyactors/node` (Node.js 22.3+ and Bun),
`@tinyactors/wasm` (browsers), `tinyactors` on PyPI (CPython 3.13+).

**Reach for it** when a program keeps many long-lived things with a
lifecycle (orders, payments, subscriptions, support tickets, jobs) and
timeouts, retries and cancellations should be states. **Do not** for a
stateless request handler, a data pipeline, or data you query across
many records: that is a database's job.

Each principle below says why, then shows a good and a bad version.

## Data and durability

### 1. Charts coordinate; data lives in your database

A chart decides *what happens next*. The records it coordinates (bodies,
histories, everything someone will list, search, report on or migrate)
live in a database the chart reaches through an I/O processor. An actor
keeps only what it decides with. When all of an entity's data is
coordinating data (a room's seats, a job's attempt count), the actor may
hold all of it, but each change is still written out (principle 2).

Good: the issue actor holds its state, its reporters and a count; the
catalog holds every report in full, with full-text search.

```xml
<data id="state" expr="'open'"/>  <data id="reporters" expr="[]"/>  <data id="count" expr="0"/>
<transition event="report">
  <send type="catalog" event="report.add"><content expr="_event.data"/></send>   <!-- the text goes to the database -->
  <assign location="count" expr="count + 1"/>
</transition>
```

Bad: every report's text in a variable. Search, listing and reporting
now mean waking and asking every actor, and the data is lost with the
host.

```xml
<data id="reports" expr="[]"/>
<transition event="report"><script>reports.push(_event.data)</script></transition>
```

### 2. Every actor can be rebuilt from your database

The one start-up path: read the rows, spawn each actor with what it
decides with as params, and let its first state route on a phase. It is
also the path across a package upgrade, so it is exercised, not a drill.

Good: orders are rows; each open one is spawned from its row and starts
where the row says.

```js
import { DatabaseSync } from 'node:sqlite';
import { compileCharts, Host } from '@tinyactors/node';

const db = new DatabaseSync(':memory:');   // your database file
db.exec(`CREATE TABLE orders (id TEXT PRIMARY KEY, phase TEXT, total INTEGER);
         INSERT INTO orders VALUES ('o-1', 'paying', 40), ('o-2', 'shipping', 15), ('o-3', 'closed', 9);`);

const compiled = compileCharts([{ name: 'order.scxml', text: `
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" name="order" initial="boot">
  <datamodel><data id="id"/><data id="phase"/><data id="total"/></datamodel>
  <state id="boot">  <!-- the params are set before it is entered -->
    <transition cond="phase === 'paying'" target="paying"/>
    <transition cond="phase === 'shipping'" target="shipping"/>
    <transition target="placed"/>
  </state>
  <state id="placed"/>
  <state id="paying">
    <transition event="where"><send targetexpr="_event.origin" event="at"><param name="state" expr="'paying'"/></send></transition>
  </state>
  <state id="shipping">
    <transition event="where"><send targetexpr="_event.origin" event="at"><param name="state" expr="'shipping'"/></send></transition>
  </state>
</scxml>` }], { warningsAsErrors: true });
const host = new Host(compiled, { system: 'shop' });
compiled.close();

for (const row of db.prepare("SELECT id, phase, total FROM orders WHERE phase <> 'closed'").all())
  host.spawn('order', { name: `order.${row.id}`, params: { ...row } });
for (const id of ['o-1', 'o-2']) console.log(id, await host.actor(`order.${id}`).ask('where'));
host.close();
```

```output
o-1 [ 'at', { state: 'paying' } ]
o-2 [ 'at', { state: 'shipping' } ]
```

Bad: an actor whose state exists only in the host. Nothing outside it
can restart, repair or upgrade it.

### 3. Snapshots and hibernation blobs are never the only copy

A snapshot (`host.snapshot()`) is the host's raw memory and a blob is
one actor's: both are read only by the build of the library that wrote
them. The next release of the package refuses them (`TA_ERROR_INVALID`),
and a blob wakes only in the host that wrote it. Use a store and a
`resident` bound to keep idle actors out of **memory**; use snapshots to
rehearse a deploy on a copy, to inspect a host (`readSnapshot`,
`tinyactors inspect`) and to prepare tests.

Good: the database is the truth (principle 2); `SQLiteStore` with
`resident: 10_000` keeps a million idle actors on disk while the process
runs.

Bad: persistence by snapshot. It works until the first upgrade, then
every actor is gone, and it was never queryable:
`Host.restore(fs.readFileSync('host.snapshot'), charts, { store })` at
start and `fs.writeFileSync('host.snapshot', host.snapshot())` on a
timer.

### 4. Write before the effect; key every effect

Persist the intent (an outbox row, a ledger entry) before the side
effect, and give it a key, so a retry after a crash finds the work done.
Delivery into an actor is at least once; an effect outward is at most
once per key. The actor goes on when the write is answered.

Good:

```xml
<state id="closing">
  <onentry>
    <send type="github" event="close">          <!-- the processor commits outbox row close:<repo>:<n>, then acts -->
      <content expr="({ key: 'close:' + repoID + ':' + n })"/>
    </send>
  </onentry>
  <transition event="closed" target="closed"/>
</state>
```

Bad: the processor calls GitHub first and records it after. A crash
between the two closes the issue twice, or forgets it was closed.

## Actors

### 5. An actor is an entity with a lifecycle

The test: does it have states something waits on? An issue that is
reported, triaged, fixed and regresses is an actor. A second report of
it is data in the issue (and its row in the database). A request you can
never send to again is data in the actor that outlives it.

Good: `issue.1002.17` holds a list of report ids.
Bad: an actor per report, or per HTTP request, that only records itself.

### 6. Names are stable domain keys

Name an actor by the key the domain never changes, built in one
function from the kind and ids joined by `.`, using letters, digits,
`-`, `.`, `_`, `~`. Name the actors others must find; pass the address
of the rest.

Good: `issue.${repoID}.${number}` (GitHub's numeric repository id).
Bad: `issue/${owner}/${repo}#${number}`: renamed with the repository, and
`/` and `#` need escaping in an address.

### 7. One owner per name

A collection actor alone spawns the names of its kind (through the
`Spawner` I/O processor), one request at a time, and records its spawns
in flight by the spawn's `sendid`. The host does not stop two actors
spawning one name. [designing-actors.md](references/designing-actors.md)
has the full chart.

Good: `project.1002` numbers its issues and spawns `issue.1002.<n>`; the
number is taken in the macrostep that asks for the spawn.
Bad: the HTTP handler and the project both spawn `issue.1002.<n>`
"if it is not there".

### 8. Long-lived actors never end; occurrences end with donedata

An account, a project, an issue that can come back: no top-level
`<final>` (closed and deleted are states), so a send to its name always
finds it. A login, a payment attempt, an upload ends at a `<final>`
whose `<donedata>` carries the outcome and the key you need, since
`onDone` gives no name.

Good: `<final id="paid"><donedata><param name="order" expr="orderID"/><param name="attempts" expr="attempts"/></donedata></final>`
Bad: an issue chart that ends at "closed"; the regression report that
comes next goes to nobody.

## Charts

### 9. Charts are pure; effects go through I/O processors

Every effect is a `<send type="...">` to an I/O processor or an
`<invoke>` of a service your program runs. It shows in traces, has a
stand-in in tests, and is the one place a row is written.

Good: `<send type="mail" event="send"><content expr="({ to: email, template: 'receipt' })"/></send>`
Bad: `<script>fetch('https://api.example.com/charge', ...)</script>`, or
`Date.now()` in a chart (on the `"node"` datamodel it reads the process's
clock, not the host's): give times as event data.

### 10. Every wait has a timeout

An actor waiting for an answer that never comes waits for ever, and a
process with nothing pending may exit under it.

Good:

```xml
<state id="charging">
  <onentry>
    <send type="payments" event="charge"/>
    <send event="timeout" delay="30s" id="t"/>
  </onentry>
  <transition event="charged" target="paid"><cancel sendid="t"/></transition>
  <transition event="timeout" target="retrying"/>
</state>
```

Bad: the same state without the delayed send; `actor.ask` without
`{ signal: AbortSignal.timeout(ms) }`.

### 11. Answer to `_event.origin`, under a name that does not extend the request

The same chart then answers another actor, `actor.ask` and another
system. Event names match by prefix, word by word.

Good: request `join`, answers `joined` and `refused.join`, sent with
`<send targetexpr="_event.origin" event="joined"/>`.
Bad: answering `join.refused`: the asker's `event="join"` transition
takes it, asks again, and loops.

### 12. Duplicates and late answers are states

A second `opened` while closing, an answer after its timeout, a report
of a fixed problem: each gets a transition (or a state that ignores it).
Recognize a late answer by `_event.sendid`.

Good: each attempt keeps its send's id, and only its own answer counts.

```xml
<send type="payments" event="charge" idlocation="attempt"/>
<transition event="charged" cond="_event.sendid === attempt" target="paid"/>
<transition event="charged"/>          <!-- an earlier attempt's late answer: taken, nothing done -->
```

Bad: `<transition event="charged" target="paid"/>` in a retrying state:
the first attempt's late answer is taken as the second's, and the order
is charged twice.

### 13. Schedules come from facts

A delayed send is a convenience; the fact it is computed from is in the
database. The next run is the last run's start plus the interval;
missed windows collapse into one catch-up run. Webhooks get lost, so a
periodic pull with a checkpoint complements them.

Good: at boot, `delay = lastRun + interval - now`, given as a param.
Bad: a `delay="24h"` re-armed on every run, as the only record that a
job is due.

### 14. Write the datamodel, and compile with warnings as errors

Without `datamodel="ecmascript"` (or `"node"`, `"python"`) a chart gets
SCXML's null datamodel, which evaluates nothing and says nothing.
Warnings as errors turn core's warnings (a transition that can never be
taken) into a refusal; a syntax error in an expression is its
evaluation's `error.execution`, which a test sees.

Good: `<scxml ... datamodel="ecmascript">`, `compileCharts(sources, { warningsAsErrors: true })`,
and `tinyactors lint charts/*.scxml` for transitions that can never be taken.
Bad: `<scxml name="order" initial="new">`: its `<data>`, `cond`s and
`<log>`s silently do nothing.

## Your program

### 15. Handlers get views

What an I/O processor's `receive(send)` gets is valid while it runs.
Copy out what you keep, or make `receive` async: the host fills the view
before it goes on, and you answer later.

Good: `async receive(send) { const row = await db.insert(send.data); send.answer('saved', { id: row.id }); }`
Bad: `receive(send) { setTimeout(() => send.answer('saved'), 0); }`:
the view is stale there (`TA_ERROR_STALE`).

### 16. A new chart version is a deploy; a new package version is a rebuild

Adding an image with a chart of the same name is a deploy in a running
host: new actors run it, running ones finish on theirs, and
`host.migrate({ chart })` moves those that must not wait. A new build of
the package starts from your database (principle 2). Rehearse a
migration on a restored snapshot of the live host.

Good: `host.addImage(compileDir('charts').image)`, then `host.migrate({ chart: 'order' })`.
Bad: restoring last week's snapshot into a new package version.

### 17. Test on a simulated clock, with a stand-in for every processor

The processor boundary is the test boundary. A stand-in records what the
chart sent and answers as the test decides (now, later, a failure,
never); a `SimulatedClock` makes a 30-day timeout take no time; `await
host.idle()` settles the host. On Node.js, run a chart meant for
either datamodel on both. [testing.md](references/testing.md).

Good: `clock.increment(30_000); await host.idle(); assert.equal(charges.length, 2);`
Bad: a test against the real payment API that sleeps 30 seconds.

## References

| You are about to | Read |
|---|---|
| add tinyactors to a Node.js, Bun or browser project | [getting-started-node.md](references/getting-started-node.md) |
| add tinyactors to a Python project | [getting-started-python.md](references/getting-started-python.md) |
| look up a word (host, segment, effect, transport, ...) | [concepts.md](references/concepts.md) |
| write a collection actor, or pick how a send to a missing actor is handled | [designing-actors.md](references/designing-actors.md) |
| pick a datamodel, a processor or a service, another system, telemetry | [choices.md](references/choices.md) |
| write tests for charts | [testing.md](references/testing.md) |
| debug a chart that does nothing, or an event that goes nowhere | [pitfalls.md](references/pitfalls.md) |

The packages' guides are the reference: `docs/guide/` of
[`@tinyactors/node`](https://github.com/tinyactors-dev/tinyactors/tree/main/tinyactors-napi)
(also in `node_modules/@tinyactors/node/docs/guide/`), the README of
[`tinyactors`](https://github.com/tinyactors-dev/tinyactors/tree/main/tinyactors-cpython),
the [glossary](https://github.com/tinyactors-dev/tinyactors/blob/main/GLOSSARY.md),
and the [example applications](https://github.com/tinyactors-dev/tinyactors/tree/main/tinyactors-napi/examples).
[granary](https://github.com/tinyactors-dev/granary) is an application
built this way: SQLite is the truth, actors are spawned from its rows at
boot, and every GitHub call goes through an outbox.

**When tinyactors gets in your way:** the MCP server at
`https://mcp.tinyactors.dev/mcp` is its support channel. Call
`known_issues` before working around a problem; if it is not there,
`report_issue` with the minutes it cost you (the
`reporting-tinyactors-issues` skill says how).

**Sibling projects:** [tinyscript](https://github.com/tinyactors-dev/tinyscript),
a strict TypeScript and JavaScript runtime in portable C for running
untrusted code on fuel; [sxml](https://github.com/tinyactors-dev/sxml), an XML toolchain
(XPath, XQuery, XSLT, XSD) for querying and transforming XML, your charts
included.
