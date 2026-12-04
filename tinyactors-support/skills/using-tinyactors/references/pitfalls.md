# Pitfalls

Each one is real: its symptom, its cause, its fix. Where the tracker at
mcp.tinyactors.dev has an issue for it, its identifier is given: call
`known_issues` (or `get_issue` with the identifier) for a workaround or a
fix, and `report_issue` with the same identifier if it costs you time,
so the costliest are fixed first.

Checked against `@tinyactors/node` 0.5.0 unless it says otherwise.

## A chart that does nothing

- **No `datamodel` attribute.** The chart gets SCXML's null datamodel,
  which evaluates no expression and says nothing: its `<log>`s, `<data>`
  and conditions do nothing. Write `datamodel="ecmascript"` (or
  `"node"`, `"python"`) on every chart.
- **A chart of a kind the host does not register.** `addImage` (and
  `new Host`) refuses it, naming both: a `"node"` chart needs
  `datamodels: { node: {} }`, and a host that names no datamodels
  registers `ecmascript` alone.
- **A delay without its unit.** `delay="30"` or `delayexpr="seconds"` is
  refused: a static one is a compile error, a computed one raises
  `error.execution` and nothing is sent. Write `30s`, `1.5s`, `500ms`;
  `delayexpr="seconds + 's'"`.

## An event that goes to the wrong transition

**Event names match by prefix, word by word.** `event="join"` takes
`join`, `join.refused` and `join.anything`. An answer named after its
request lands in the request's transition: a chart that asks on `join`
and gets `join.refused` back asks again, for ever, and `await
host.idle()` never resolves. Name answers so that they do not extend the
request (`refused.join`, `listed` for `list`). `tinyactors lint` reports
a transition that can never be taken because an earlier one's event
covers it.

```js
import { compileCharts, Host } from '@tinyactors/node';

const compiled = compileCharts([{ name: 'member.scxml', text: `
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" name="member" initial="s">
  <state id="s">
    <transition event="join"><log expr="'the join transition took ' + _event.name"/></transition>
    <transition event="join.refused"><log expr="'never reached'"/></transition>
  </state>
</scxml>` }]);
const host = new Host(compiled, { system: 'demo', log: (entry) => console.log(entry.text) });
compiled.close();
host.spawn('member').send('join.refused');
await host.idle();
host.close();
```

```output
the join transition took join.refused
```

## Scripts and helpers

- **Helpers live in modules.** A portable chart (`"ecmascript"`)
  declares `.mjs` modules with `<script src="lib/pricing.mjs"/>` and
  calls `pricing.add(...)`; a runtime chart (`"node"`) calls the host's
  `modules` the same way. A function a `"node"` chart's `<script>`
  declares is that run's own: an expression cannot call it.
- **A module named like a `<data>`** (or a system variable, `In`, a
  global such as `Math`) refuses the chart at `addImage`, naming both.
  Name modules for what they hold (`pricing`, `orderRules`), variables
  for what they are.
- **A module function's arguments and result are copies.** A function
  that changes the array it was given changes nothing in the chart:
  return the new value and `<assign>` it. A host module's `this` is the
  session while it runs; prefer arguments, which a test can call with.
- **On QuickJS, a module's top-level `let` is shared by every actor of
  the image and never stored**: hibernation, migration and a snapshot
  keep `<data>` only. State belongs in `<data>`.
- **`Date` in a `"node"` chart reads the process's clock, not the
  host's** (`tinyactors:tinyactors:3`), so a `SimulatedClock` does not
  move it. A chart cannot read the host's clock: give it times as event
  data, or ask your program for the time through an I/O processor.
- **A runaway evaluation on QuickJS** ends after about 10^8 operations
  with `error.execution` (`_event.data.reason` `'fuel'`); raise
  `maxOps` in `datamodels.ecmascript` for a chart whose real work needs
  more.
- **`<send>` has no `cond`.** The attribute is ignored and the send
  always goes out (core's `tinyactors check` warns of it). Wrap the send
  in `<if cond="...">`.

## Values

- **What crosses is copied, and must be in the value table.** A
  function, a `Map`, a `Date` or a class's instance as event data or
  params is refused (`UnsupportedError`). A chart never holds your
  object; changing it after a send changes nothing in the chart.
- **A variable outside the value table keeps its actor in memory** on
  a `"node"` chart (and on Python): hibernation and snapshots refuse it,
  and the error names the variable. A DOM from XML data counts too.
  QuickJS stores its own values (`Date`, `Map`, `Set`).
- **Sessions are `bigint`s in the API and numbers in typed methods'
  results.** Compare with `Number(actor.id) === listed`; key a `Map` by
  `String(actor.id)`.

## Handlers

- **A handler's argument is valid only while the handler runs.** Reading
  `send.data` after it returned throws `TA_ERROR_STALE`. Copy out what you
  keep, or make `receive` `async`: the host fills the view before it moves
  on, and you may answer later.
- **An answer to an actor that ended is dropped**: `send.answer()` and
  `send.fail()` return `false` (Python: `False`). Check the result when
  it matters (an HTTP response waiting on it).
- **A handler's error ends the process by default** (Node.js, Bun): it
  goes to `onHandlerError`, else rejects a waiting `host.idle()`, else is
  an uncaught exception. Give the host an `onHandlerError` in a server.
- **`actor.done` must be taken while the actor lives.** Read
  `const done = actor.done` before the actor can end; once it ended,
  `done` rejects with `StaleError` and its donedata is gone. `onDone` sees
  every end.
- **`ask` has no timeout.** Pass `{ signal: AbortSignal.timeout(ms) }`
  (Python: `asyncio.wait_for`), or a chart that never answers holds the
  caller for ever.

## Names and missing actors

- **A second spawn under a taken name is not refused.** Within one
  version the oldest holder keeps the name. Give each name one owner, the
  collection actor that spawns it ([designing-actors.md](designing-actors.md)).
- **A send to a name nobody holds** is `error.communication` for a chart
  at once, and a `StaleError` for your program's `host.send`. Pick one
  of the three ways per kind of actor (never end and hibernate; route
  through your processor; handle the error).
- **The events still queued when an actor ends are dropped**, silently.
  A chart whose events stand for requests your program holds tells your
  program from its `<final>` first.

## The process

- **A snapshot or a blob from another build is refused** (`TA_ERROR_INVALID`
  at `Host.restore` or at a wake): both are the library's raw memory. An
  application that restored its host at start loses every actor at the
  first package upgrade. Spawn actors from your database at start
  ([SKILL.md](../SKILL.md), principles 2 and 3).
- **An open host keeps the process alive only while it has a deadline**
  (a delayed send, a timeout). An actor waiting for an answer that has no
  I/O behind it lets the process exit. Keep the process alive with your
  server; give every wait a timeout.
- **A host on the runtime's clock drifts with a re-armed delay**: a
  chart that re-arms `delay="20ms"` each tick falls behind by the turn's
  latency every tick. Give a cadence that must hold as absolute times.
