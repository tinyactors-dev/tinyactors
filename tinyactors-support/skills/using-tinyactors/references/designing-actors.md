# Designing actors: collection actors and missing actors

The principles are in [SKILL.md](../SKILL.md); this file holds the two
patterns that need a whole chart or a table.

## A collection actor

The one owner of a kind's names (principle 7). A hierarchy stays
shallow, and actors find each other by name, not by holding references:

```
tracker                         one; owns which projects exist (from GitHub's repository list)
└── project.<repoID>            owns which issues exist, numbers them, finds duplicates
    └── issue.<repoID>.<n>      one issue's lifecycle
        └── upload.<...>        one attachment on its way; ends
auth                            owns logins and users
├── login.<state>               one sign-in; ends
└── user.<githubID>             roles, grants, news
    └── grant.<id>              one client's tokens
```

A collection actor that spawns tickets by name, refuses a duplicate, and
answers once the spawn is done:

```js
import { compileCharts, Host, Spawner } from '@tinyactors/node';

const desk = `
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" name="desk" initial="open">
  <datamodel>
    <data id="tickets" expr="({})"/>    <!-- number -> true, from the moment its spawn is sent -->
    <data id="creating" expr="({})"/>   <!-- spawn sendid -> {number, asker} -->
    <data id="sid"/>
  </datamodel>
  <state id="open">
    <!-- a macrostep is atomic: the number is taken in the step that asks for the spawn -->
    <transition event="open" cond="_event.data.number in tickets">
      <send targetexpr="_event.origin" event="refused"><param name="reason" expr="'exists'"/></send>
    </transition>
    <transition event="open">
      <send type="spawn" event="spawn" idlocation="sid">
        <content expr="({ chart: 'ticket', name: 'ticket.' + _event.data.number,
                          params: { number: _event.data.number } })"/>
      </send>
      <assign location="tickets[_event.data.number]" expr="true"/>
      <assign location="creating[sid]" expr="({ number: _event.data.number, asker: _event.origin })"/>
    </transition>
    <transition event="spawned" cond="_event.sendid in creating">
      <send targetexpr="creating[_event.sendid].asker" event="opened">
        <param name="address" expr="_event.data.address"/>
      </send>
      <script>delete creating[_event.sendid]</script>
    </transition>
    <transition event="error.communication" cond="_event.sendid in creating">
      <send targetexpr="creating[_event.sendid].asker" event="refused"><param name="reason" expr="'could not start'"/></send>
      <script>delete tickets[creating[_event.sendid].number]; delete creating[_event.sendid]</script>
    </transition>
  </state>
</scxml>`;
const ticket = `
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" name="ticket" initial="open">
  <datamodel><data id="number"/></datamodel>
  <state id="open"/>
</scxml>`;

const compiled = compileCharts([{ name: 'desk.scxml', text: desk }, { name: 'ticket.scxml', text: ticket }],
  { warningsAsErrors: true });
const host = new Host(compiled, { system: 'support', ioProcessors: { spawn: new Spawner() } });
compiled.close();
const support = host.spawn('desk', { name: 'desk' });
console.log(await support.ask('open', { number: 4711 }));
console.log(await support.ask('open', { number: 4711 }));
console.log(host.actor('ticket.4711').address.text);
host.close();
```

```output
[ 'opened', { address: 'tinyactors://support/#_scxml_2' } ]
[ 'refused', { reason: 'exists' } ]
tinyactors://support/#_scxml_2
```

A request that comes while a spawn is in flight must not be lost: either
refuse it (as above, the name is taken in the same macrostep) or keep it
with the spawn's record and forward it on `spawned`.

## A send to an actor that is not there

Choose per kind of actor (the guide `docs/guide/missing-actors.md` shows
each):

| The actor | The way |
|---|---|
| long-lived, a known set | it never ends and hibernates: a send to its name wakes it (after a restart, it is spawned again from its row) |
| made on demand, or not an actor (a user who may be offline) | your I/O processor routes the send, or the collection actor makes it |
| short-lived, ends on its own | the sender handles `error.communication`, which a send to a name nobody holds gets at once |

## Examples to read

- `tinyactors-napi/examples/chat-rooms/`: workspaces (collection actors),
  rooms that never end, connections that end, the Spawner, all three ways
  of a missing actor.
- `tinyactors-napi/examples/order-fulfillment/`: payment and shipping as
  invoked services, timeouts, retries, cancels.
- [granary](https://github.com/tinyactors-dev/granary): SQLite as the
  truth, issue actors spawned from rows at boot, an outbox for GitHub.
- `tinyactors-support/charts/` in the monorepo: the tracker above.
