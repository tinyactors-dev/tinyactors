# The choices an application makes

Each choice below says when to pick which, and what it costs. The
packages' guides have the details (`docs/guide/<name>.md` in
`@tinyactors/node`; the Python README's sections of the same names).

## The datamodel: ecmascript or node (Node.js, Bun)

Each chart declares its kind, and the host registers the kinds its charts
declare with `datamodels` (`{ ecmascript: {...}, node: {} }`); a host
that names none registers `ecmascript` alone, and `addImage` refuses a
chart of a kind the host does not register.

| | `datamodel="ecmascript"`: a portable chart | `datamodel="node"`: a runtime chart |
|---|---|---|
| Runs chart code in | QuickJS, a separate engine in the package, with no I/O | your own engine (a `node:vm` context per host) |
| Pick it for | charts that run everywhere (Node.js, Bun, a page, Python), and charts you did not write | charts you wrote, whose logic is your application's own functions |
| Its logic | `.mjs` modules the chart declares (`<script src="lib/pricing.mjs"/>`), stored in the image, called as `pricing.add(...)` | the host's `modules` option, called as `pricing.add(...)` with the session as `this` |
| Limits | `datamodels: { ecmascript: { maxOps, memoryLimit } }`; a busy loop or a hoard ends in `error.execution` | none: a `vm` context is not a security boundary |
| Hibernation stores | QuickJS's own values too (`Date`, `Map`, `Set`, cycles) | values of the value table only (a `Map` or `Date` in a variable keeps the actor in memory) |
| Scripts | a chart-level script runs as global code of the actor | every `<script>` is a function body: its names are that run's |

A host may run both kinds side by side. With Python,
`datamodel="python"` charts are trusted code; `ecmascript` charts run on
QuickJS.

## Where data lives, and hibernation

Your database is the truth, and every actor is spawned again from its
rows at start ([SKILL.md](../SKILL.md), principles 1 to 3). The host's
own ways of keeping actors are not durability: a hibernation blob and a
snapshot are read only by the build of the library that wrote them, and
the next release refuses both.

| Way | What it is for | Not for |
|---|---|---|
| **your database** | the truth: rows written through an I/O processor, actors spawned from them at start, with a first state that routes on a phase | — |
| **store + `resident`** (hibernation) | memory: idle actors as blobs while the process runs, so memory holds only the busy ones | a restart, an upgrade, a backup |
| **snapshots** (`host.snapshot()`, `Host.restore`, `readSnapshot`) | a copy of the host at one moment: rehearse a deploy or a migration on it, inspect it, start tests from it | a restart, an upgrade, a backup |

A store keeps many mostly idle long-lived actors out of memory:

```js
import { compileCharts, Host, MemoryStore } from '@tinyactors/node';

const compiled = compileCharts([{ name: 'account.scxml', text: `
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" name="account" initial="active">
  <datamodel><data id="balance" expr="0"/></datamodel>
  <state id="active">
    <transition event="deposit"><assign location="balance" expr="balance + _event.data.amount"/></transition>
    <transition event="balance"><send targetexpr="_event.origin" event="current"><param name="balance" expr="balance"/></send></transition>
  </state>
</scxml>` }]);
const store = new MemoryStore();            // SQLiteStore('accounts.db') keeps them in a file
const host = new Host(compiled, { system: 'bank', store, resident: 1 });
compiled.close();

const accounts = ['a.1', 'a.2', 'a.3'].map((name) => host.spawn('account', { name }));
for (const account of accounts) account.send('deposit', { amount: 10 });
await host.idle();
console.log('blobs in the store:', store.blobs.size);
host.actor('a.1').send('deposit', { amount: 5 });   // wakes a.1 from its blob
console.log(await host.actor('a.1').ask('balance'));
host.close();
```

```output
blobs in the store: 2
[ 'current', { balance: 15 } ]
```

An actor hibernates only at rest: no events waiting, no invoked
services or child charts running, and every variable a value its
datamodel can write out.

## An I/O processor or an invoked service

| | I/O processor (`<send type>`) | Service (`<invoke type>`) |
|---|---|---|
| Lifetime | one send, one optional answer | while the invoking state is active; cancelled when it is left |
| Shape | an object with `receive(send)` | a handler `(invocation) => service`, the service with optional `receive(send)` and `stop()` |
| Talks back | `send.answer`, `send.fail` | `invocation.sendBack(event, data)`, `invocation.done(data)` (`send_back`, `done` in Python) |
| Pick it for | a request and its reply: a database write, an HTTP call, a mail | something that runs: a connection, a subscription, a subprocess, a long computation |
| Blocks hibernation | no | yes, while it runs |

A service's failure (no handler for its type, a handler that throws) is
`error.communication` for the invoker. A restored host announces each
service that was running, so your handler starts it again.

## Spawner and collection actors

`<invoke>` of a chart starts a child that stops when the state is left.
For actors that outlive their creator's state, give the host
`ioProcessors: { spawn: new Spawner() }` (`tinyactors.Spawner()`): a
chart sends `{chart, name, params}` and gets `spawned` with `{name,
address}`, or `error.communication`. The actor that sends those is a
collection actor, the one owner of those names
([designing-actors.md](designing-actors.md)).

## ask, or a send and a transition

`await actor.ask(event, data)` is for your program asking an actor and
waiting for its answer (a status page, an admin command, a test). Between
actors, send and handle the answer in a transition, with a timeout: a
chart never blocks.

## Other systems

A send to another system's address (`tinyactors://billing/...`) goes to
your host's `transport` handler. Your transport carries `send.message`
(over a socket, a queue, HTTP) and the other side gives it to its
`host.send(message)`; a failure it learns of is `host.fail(target,
sendid)`. Encoding, delivery and trust are yours. Use it for actors in
another process, another machine or a browser; inside one process, one
host with several segments is simpler. Guide: `other-systems.md`.

## Telemetry

Give the host's config a `telemetry` section and the `telemetry` handler
an exporter: the core encodes traces and logs as OTLP for your collector,
and `host.metrics()` gives the counters. A W3C `traceparent` passed to
`spawn` or `send` continues your request's trace through the actors.
Guide: `telemetry.md`.

## A new version of a chart

Adding an image with a chart of the same name is a deploy: new actors run
the new version, running ones finish on theirs. To move running actors,
`host.migrate({ chart })`: each moves at its stable point, keeps its
session, states (matched by id), timers and services, and first gets
`error.platform.upgrade` with its old variables. Rehearse a migration on
a restored snapshot. Guides: `migration.md`, `snapshots.md`.
