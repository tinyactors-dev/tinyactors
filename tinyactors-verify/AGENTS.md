# tinyactors-verify

Verify simulates, fuzzes and shows any tinyactors application. The design is [docs/proposals/verify.md](../docs/proposals/verify.md); read it first. Its one idea: **every part of the verification runtime is a statechart.** World processors (the services an application talks to, with state), drivers (people and operators), monitors (promises), links (one per connection: up, down, slow, failing, losing answers, duplicating, reordering), the chooser (every choice) and the episode are charts on the `ecmascript` datamodel, run by Verify's own host beside the application's charts. From one application's point of view another application is just an I/O processor at the end of a link. Code stays small and generic: the host setup, one relay processor, storage, adapters to live systems, the server and the rendering.

This file is the contract the parts are built to. When you need to change it, change it here in the same commit, and say so in your report.

## Layout

- `bin/verify.mjs`: the command. `verify server <world> [--host H] [--port P]` serves the UI and the protocol below for one world. `verify fuzz <world> [--seed N] [--budget MS] [--horizon MS] [--no-keep]` replays the world's kept findings, then runs episodes with the sampling chooser, and prints the first finding, shrunk and explained, as text (the agent's loop; "Findings" below).
- `src/`: the code. Loading a world, the host, the relay, turning the core's trace into steps, the server.
- `charts/`: Verify's own runtime charts (link, chooser strategies, episode, the boundary monitors), SCXML on `ecmascript`.
- `worlds/<name>/`: a world. `worlds/obsidian/` is the first: the Obsidian plugin publishing to tinyactors.dev through tinyactors-support's news charts.
- `ui/`: the visualization, served as files: web components, an import map, no bundler, no framework.
- `test/*.test.mjs`: node's test runner (`mise run test`).
- `mise/tasks/`: `test`, `deploy` (Ruby file tasks; `mise/verify.rb` holds what they share).

## Loading an application: the world file

An application is loaded into Verify, unchanged, through a world file, `worlds/<name>/world.xml`, in the namespace `https://tinyactors.dev/ns/verify`. `src/world.xsd` is its schema, checked by sxml (`@tinyactors/sxml`, in the process) before anything compiles; a file it refuses is reported with every problem's line and column. Paths are relative to the world file. `verify server` and `verify fuzz` take the file, or the directory that holds `world.xml`.

```xml
<world xmlns="https://tinyactors.dev/ns/verify" xmlns:v="https://tinyactors.dev/ns/verify"
       xmlns:html="http://www.w3.org/1999/xhtml" name="obsidian" system="verify" seed="1">
  <runtime src="../../charts/"/>                                   <!-- optional: Verify's runtime charts; default charts/ -->
  <application name="plugin" src="../../../tinyactors-support/obsidian/charts/"/>
  <application name="server" system="support"
               src="../../../tinyactors-support/charts/newsroom.scxml ../../../tinyactors-support/charts/post.scxml">
    <actor chart="newsroom" name="newsroom" params='{"...": 1}'/>   <!-- what to spawn; none: the image's boot actors -->
  </application>
  <processor type="site" chart="site.scxml" answers='{"site.push": ["site.pushed", "site.refused"]}' v:icon="globe"/>
  <builtin type="spawn" processor="spawner"/>                        <!-- the package's Spawner, unlinked -->
  <link from="plugin" type="http" to="server" actor="newsroom" condition="up"/>
  <link type="site" to="site"/>
  <driver name="writer" chart="writer.scxml" count="2" params='{"...": 1}'/>
  <monitor name="live" chart="live-at-revision.scxml" watches="site"/>
</world>
```

- `world`: `name` (required); `system`, the world host's system id, and the applications' when they name none (default: the first application's `system`, else `verify`); `seed`, the chooser's and the trace IDs' seed (default 1).
- `application`: `name` (required, unique among parts); `src` (required): a directory (every `.scxml` under it, sorted by path, as `compileDir`), one or more chart files separated by spaces (compiled together), a system manifest (a `<system>` root), or a `.tai` image (no SCXML source for the picture then); a `<script src>` or `<invoke src>` is read relative to the chart that names it. `system`: the system id its charts write in addresses (tinyactors-support's charts hardcode `tinyactors://support/@...`). `next`: the application's next version, in the forms of `src`, which the operator deploys. `snapshots` (`2s`, `500ms`, `5min`): its host snapshots this long after each change, as tinyactors-support's host does in production, so a crash loses what came after; none: only the operator's `snapshot` and a graceful `restart` take one. Its `<actor>`s are spawned with their `name` and `params` (JSON); with none, the image's boot actors.
- `processor`: a world processor, a chart with state at the far end of a link. `type` (required), `chart` (required), `name` (default the type; its actor's name), `params` (JSON spawn params), `answers` (JSON, per request event the answers its real counterpart gives, for the `answers` boundary monitor).
- `builtin`: a processor type served by code, unlinked. `processor="spawner"` is `@tinyactors/node`'s `Spawner`; `children` spawns as it does (`spawned` {name, address}), in the host of the application the content's `application` names, else the spawner's own application's, else the application that has the chart, and tells the spawner `actor.done` {name, address, data} when the child reaches a final state (its donedata), as an application's own code would (the plugin's `publish()` awaits `actor.done`); `operator` is the host's operations for an operator driver ("The runtime's messages", Operator).
- `link`: one connection. `type` (required, the `<send type>` it carries), `to` (required, a part), `from` (a part, an application actor's name, or a prefix of actors' names ending in `*`, such as `phone.*`, for one application's actors on several devices; absent: a send of that type from any part; the relay picks a link from the sender's name first, then its prefix, then its part, then any), `actor` (the far end's actor name, for an application; default `to`), `chart` (default `link`), `condition` (`up`, `down`, `slow`, `failing`, `lossy`, `duplicating`, `reordering`; default `up`), `conditions` (the ones `verify fuzz`'s weather may give it; default all seven: a link to a disk or the browser on the same device is `up` only), `params` (JSON spawn params of its link actor, such as `{"lateBy": "2400s"}`), `id` (default `from>to`, `*>to` without `from`; required when two links would share one).
- `driver`: `chart` (required), `name` (default the chart's file name), `count` (default 1; actors `name.1` ... `name.N` when more than one), `params`.
- `monitor`: `chart` (required), `name`, `watches` (part names, for the picture), `params`.
- Metadata: any attribute in the `v:`, `html:` or `svg:` namespace on `world`, `application`, `actor`, `processor`, `link`, `driver` or `monitor`, given to the UI as `meta` keyed by prefix. The vocabulary is in `ui/README.md`.

**Hosts.** Verify's runtime charts, the world's charts and the applications of the world's `system` run in one `Host`, the world host; an application of another system runs in a `Host` of its own, one per system. All of them run on one `SimulatedClock`. Every image has a slot (the applications' in the world file's order, then Verify's runtime charts, then the world's charts, then each application's `next`), and the slot is its segment in whichever host loads it: a host loads its own images and an empty one-chart filler in each slot below them, so a session id (which carries its segment) names one actor across all hosts. The fillers work around the core: a segment whose every chart a later one replaces, and which has no actors, is retired at the host's first turn, so a host holding a second application of the same charts (a plugin per device) could spawn only the later one's, and a host loading only its own images starts at segment 0, where its session ids repeat another host's. A host that could load an image at a chosen segment, or keep session ids unique across hosts some other way, would need no fillers (tinyactors:tinyactors:22). Two applications of the same charts need hosts, and systems, of their own. A send to another system's address reaches the actor of that name or session in that system's host (each host's `transport`), its trace context kept. An application with a host of its own can be restarted from its snapshot while the world goes on; one that shares the world host can only start again from its `<actor>`s (a snapshot of the world host would hold the world too).

Every chart Verify spawns gets `chooser` and `episode` (their addresses) in its spawn params, beside its own, and keeps those its `<data>` declares. Verify spawns, in order: the chooser (`seed`), the episode, the boundary monitors of the runtime (`unanswered`, `answers` with `may` from the processors' `answers`, `errors`), the world processors, a link per `<link>` (`name` its id, `far` the far end's address, `condition`), the drivers, the monitors, then the applications' actors.

**Sends without a far end.** Before a run, every `<send type>` of every loaded image is read with the core's command (`tinyactors disassemble -f json`, tinyactors-core 0.7.0, pinned in `mise.toml`; `TINYACTORS` names another binary) and checked against the links: a type no link of that part (or of any part) carries, other than `relay` and a `builtin`, is printed by `verify` (`verify: no far end: ...`) and listed in `/api/world` as `unconnected` `[{ part, chart, type, events }]`. A send whose type is computed (`typeexpr`) cannot be checked: `disassemble` writes it as a send to the actor itself (tinyactors:tinyactors:19), so it fails only at run time.

## The runtime's messages

All of these are events between actors, in the world host unless said otherwise. Names and fields here are the starting contract.

- **Relay** (`src/relay.mjs`). A send of a linked type `T` from any actor goes to the relay processor, which sends `link.request` `{ id, from, type, event, data }` to the link actor of that connection (the link of the sender's part first, else one with no `from`), continuing the send's trace, and keeps the send open. The link answers with `<send type="relay">` `link.answer` `{ id, event, data }` or `link.fail` `{ id }`; only then does the relay call `send.answer()` (with the link's step's traceparent, so the answer's step is caused by the link's) or `send.fail()`. `send.fail()` takes no traceparent (tinyactors:tinyactors:20), so the relay tells the trace reader which link step failed the send, and the `error.communication` step's `cause` is that step. Nothing else in code decides an outcome. `relay` is the relay's own type; a chart sends it nothing else.
- **`link.request`** `{ id, from, sender, type, event, data, replyTo }`: `from` the sender's part, `sender` its actor name when it has one; `replyTo` (an address) when a chart sends it to a link itself, which then answers that address with `link.answer`/`link.fail` instead of the relay.
- **Link** (`charts/link.scxml`). Holds the connection's condition (`up`, `down`, `slow`, `failing`, `lossy`, `duplicating`, `reordering`), set by `link.condition` `{ condition }` from a person, a driver or the episode. Per request it asks the chooser which outcome its condition allows, then forwards the request to the far end as the original event with the original data, and treats the far end's answer as the outcome says. The outcomes: `deliver`; `refuse` (`link.fail` before the far end acts); `lose` (the far end acts, the answer is dropped); `drop` (nothing arrives); `late` (the answer after `lateBy`, default 120 s); `duplicate` (the far end gets it twice, the first answer counts); `hold` (the answer waits for the next one, at most `holdFor`, 30 s). `up` delivers, `down` refuses, `failing` delivers or refuses, `lossy` delivers, loses or drops, `slow` delivers or is late, `duplicating` delivers or duplicates, `reordering` delivers or holds. The forwarded event's data carries `via` `{ link, from, sender }`: a far end that stands for an application's code learns who asked (the Obsidian gateway reads which publication from `sender`). The link reports `forwarded`, `answered` `{ request, answer, outcome }`, `lost`, `dropped`, `refused` and `condition` observations, keyed `<link> <id>`.
- **World processor.** Receives the original event, decides from its state, and answers the link with `world.answer` `{ id, event, data }`, `id` the forwarded event's `_event.sendid`, or `world.fail` `{ id }` (the request could not be done: the requester gets `error.communication`). A `world.answer` without `event` acknowledges a notification (a `<send type>` its sender expects no answer to): nobody hears it, and the `unanswered` monitor counts it answered. A world processor that answers later than at once (a spawned exchange per request) answers the link's address it got as `_event.origin`. It reports what a person could see as `observation` `{ kind, key, ... }` to the episode (`episode`, given at spawn).
- **Chooser.** One actor named `chooser`. `choose` `{ question, options: [{ value, weight }], ref }` is answered to the asker with `chosen` `{ question, value, ref }` (`ref` tells an asker with several questions open which one). The first option is the simplest (no fault, rest): a shrink or a replay past its journal answers it. A replay matches answers by question: the n-th time a question is asked it gets the journal's n-th answer to that question, so a simplified answer that makes a chart ask fewer questions leaves the other questions' answers in place. The chooser keeps every answer with its options in `made` (`journal.get` answers `journal` {made, diverged, seed}); sampling uses a generator of its own (QuickJS's `Math.random` and `Date` are the process's). The strategy is the chooser's chart: sampling (seeded), person (asks the UI through the relay and waits), replay (from a journal).
- **Episode** (`charts/episode.scxml`). Every observation goes to it, and it passes each on to every monitor; findings come back to it. In `verify server` it has no budget and changes no condition; in `verify fuzz` it changes each link's condition from the chooser (its weather) and ends at the first finding. The host's error counters reach it as `error` observations (`{ kind: 'error', key: chart, event, count }`) after each settled turn. The server streams `observation`, `finding` and `link` from the episode's steps: an observation of kind `condition` is the stream's `link`, every other one an `observation`, each with the step that sent it as its `cause` and that step's actor as `actor`.
- **Monitors** receive observations from the episode and report `finding` `{ promise, key, message }` to it.
- **Operator** (`src/operator.mjs`, the `operator` builtin). A driver chart acts on an application's host with `<send type="operator" event="A">` `{ application }` (default: the world's first application), `A` one of `snapshot` (keep its host's snapshot now; refused for an application in the world host, and while a migration runs), `restart` (graceful, as at SIGTERM: a snapshot now, its host closed and restored from it at once; the asks its actors had open through a link are forgotten, so a late answer reaches nobody), `crash` (its host closed and restored from the latest snapshot, the operator's or a periodic one: its actors as they were then, the world as it is now, what came after lost; with no snapshot, as `rebuild`; in the world host, `restart` and `crash` are `rebuild`), `rebuild` (its actors end and its `<actor>`s start again from the images: what they held is gone, what the world processors kept is not) and `deploy` (add the application's `next` image and migrate every running actor to it; with `{ migrate: false }` only add it, so actors spawned from then on run the new version and those running finish on theirs, as the Obsidian plugin loads a release's charts). Code does it once every host is idle (a host cannot be snapshot from a handler) and answers `operator.done` `{ action, application, ... }` or `operator.refused` `{ action, application, reason }`. When is the driver's choice, from the chooser: `test/worlds/shop/world/operator.scxml` snapshots every five seconds, and the chooser may make one of those a restart.

## Findings

What `verify fuzz` does with a finding, so an agent acts on it without opening the UI (`src/episode.mjs`, `explain.mjs`, `shrink.mjs`, `regressions.mjs`, `fuzz.mjs`):

1. **Kept findings first.** Every file `findings/<world>.<promise>.<key>.json` beside the world file whose `world` is this world's name is replayed before any search: `{ world, promise, key, message, at, seed, horizon, images, journal: [{ question, value, options }], steps }`. `images` holds the SHA-256 of every image the run loaded (each application's by its name, `verify` for the runtime charts, `world` for the world's charts) and of the world file itself (`world file`, for its links and conditions); `journal` is the chooser's every answer in the order asked; `steps` is the run's fingerprint up to the finding (`<actor's name> <event> <exited>><entered>` per step). A replay ends one of three ways:
   - **still fails** (exit 1): the same promise and key broken again;
   - **fixed**: an image changed since the run was kept (a record without `images` counts as changed), the replay made every fault the kept run made (each answer that is not its question's first option, at the same place), and it breaks no longer that promise for that key. The report names the changed parts and fuzz deletes the file (not with `--no-keep`). A fixed finding is no failure;
   - **harness error** (exit 3): the images are the ones the run was kept with, but the replay takes another step, cannot make a recorded answer, or ends without the finding (Verify or the host is not deterministic); or an image changed and the replay could not make one of the kept run's faults, so it never reached the finding's situation and says nothing about a fix (find the finding again on the changed world and keep that run). The report names the first step or answer that differs, nothing else runs, and no file is deleted.

   Commit these files with the world, and commit the deletion of a fixed one with its fix.
2. **Search.** Episodes, a seed each from `--seed`, the chooser sampling, to the budget. A finding whose promise and key are already known (a kept one that still fails, or one found earlier in this search) is not new: the episode runs on past it, so a known bug does not hide another.
3. **Shrinking.** Delta debugging over the run's faults (answers that are not their question's first option, which by the chooser's convention is no fault): a share of them is simplified to the first option at once, halves first, then quarters, down to one at a time, and a share whose simplification still makes the same monitor report the same finding (`promise` and `key`) stays simplified. It ends when simplifying any one remaining fault loses the finding (the run is 1-minimal, and the text says so) or after 1000 replays (the text says it may shrink further). A journal is smaller with fewer faults, then shorter; what is kept is the journal the replay really made.
4. **Kept.** The shrunk run is written to `findings/` (unless `--no-keep`; an existing file for the same promise and key is left alone).
5. **The text.** The finding, how it was found and shrunk, the answers that break it (`answer N, <question>: <value>`; every other answer is the simplest), and every step it depends on, oldest first: a step depends on its cause and on its actor's previous step (the state it acted from), so a far end's earlier work, such as a first charge whose answer was lost, is there too. Actors by name (`order`, `link shop>payments`), a link's chooser answer at the step that took it (`chose lose`), what a link reported in brackets (`[lost]`), steps that took no transition and Verify's bookkeeping actors (chooser, episode, boundary monitors) left out, at most 80 lines.
6. **Missing pieces** (`src/missing.mjs`), after the finding text, informational, exit status unchanged. *Waited for and never sent*: the core's lint (`tinyactors lint -f json`, rule `unsent-event`) over each application's charts on their own (a one-chart application beside an empty chart, since the rule needs charts compiled together; a `.tai` application is not linted) names each event a chart handles that none of its application's charts sends, so only the world can; listed is each one no search episode delivered to that application's actors (`<application>: <chart> in <state> waits for <event>`). *Observed and read by no monitor*: each observation kind the search's episodes produced that no transition on `observation` of a runtime or world chart reads, judged from the core's `transitions` report: a condition naming `kind === 'x'` reads x, one naming no kind reads every kind. `condition` is Verify's own. A monitor that takes a transition only when something breaks still reads its kind.

Exit status: 1 a new finding or a kept one that still fails, 3 a harness error, 0 none (fixed ones included), 2 a command line not understood.

## The server's protocol

`verify server` serves `ui/` at `/`, the packages the UI imports at `/vendor/<package>/...` (from `node_modules`, so the import map points there), and:

- `GET /api/health`: `{ "ok": true, "world": name }`.
- `GET /api/world`: the topology: applications, processors, links with their conditions, drivers, monitors, and every chart's SCXML source and name, so the UI can draw any chart with scxmljs.
- `GET /api/stream`: server-sent events, one JSON object each: `step` (one macrostep: actor, chart, event, states exited and entered, transitions taken, sends with their targets, the causing step), `link` (a condition changed), `observation`, `finding`, `clock` (`{ now, running, speed }`), `choice` (a question for a person).
- `GET /api/commands`: every action a person can take now, each `{ name, args, icon, group }`: each link's conditions, each driver's accepted events, time (pause, step, run, fast, next timer), rewind. The command palette is built from this list, so a new fault appears in it without UI changes.
- `POST /api/command` `{ name, args }`: does one of them.

### The shapes

What the UI reads, exactly. Ids are strings (an actor's session id, a bigint in `@tinyactors/node`, as decimal text). Times (`at`, `now`, `delay`) are the simulated clock's milliseconds. A field the server cannot fill yet is left out, never invented; the UI draws what it gets.

`/api/world`:

```json
{
  "name": "obsidian",
  "applications": [{ "name": "plugin", "meta": {} }],
  "processors":   [{ "name": "site", "chart": "site", "meta": {} }],
  "drivers":      [{ "name": "writer", "chart": "writer", "count": 2, "meta": {} }],
  "monitors":     [{ "name": "live-at-revision", "chart": "live-at-revision", "watches": ["site"], "meta": {} }],
  "links":        [{ "id": "plugin>server", "from": "plugin", "to": "server", "type": "http", "actor": "7", "condition": "up", "conditions": ["up", "down", "slow", "failing", "lossy", "duplicating", "reordering"] }],
  "charts":       { "publication": { "source": "<scxml ...>" } },
  "actors":       [{ "id": "12", "chart": "publication", "group": "plugin", "parent": "3", "configuration": ["idle"] }],
  "clock":        { "now": 0, "running": false, "speed": 1 }
}
```

- An actor's `group` is the part it belongs to: an application's, processor's, driver's or monitor's `name`, a link's `id` (its link actor), or `verify` (the chooser, the episode). `parent` is the actor that spawned it, absent for one the host started.
- `meta` holds the picture's metadata from the world file: the attributes of that element in the HTML, SVG and Verify namespaces, keyed by prefix (`"html:title"`, `"svg:fill"`, `"v:icon"`). The vocabulary is in `ui/README.md`.

`/api/stream` sends one JSON object per `data:` line, with a `type`:

```json
{ "type": "step", "id": "s41", "at": 1200, "actor": "12", "chart": "publication",
  "event": { "name": "publish", "data": {} }, "cause": "s40", "message": "m17",
  "exited": ["idle"], "entered": ["uploading"],
  "transitions": [{ "source": "idle", "event": "publish", "targets": ["uploading"] }],
  "sends": [{ "id": "m18", "event": "news.publish", "type": "http", "target": "7", "delay": 0 }],
  "configuration": ["uploading"] }
{ "type": "actor", "id": "13", "chart": "post", "group": "server", "parent": "12", "configuration": ["draft"] }
{ "type": "ended", "id": "13", "at": 5000 }
{ "type": "link", "id": "plugin>server", "condition": "down", "at": 1300, "cause": "s42" }
{ "type": "observation", "at": 1400, "actor": "4", "kind": "live", "key": "hello", "data": {} }
{ "type": "finding", "at": 1500, "actor": "9", "promise": "live-at-revision", "key": "hello", "message": "...", "cause": "s44", "path": ["s12", "s30", "s44"] }
{ "type": "clock", "now": 1500, "running": true, "speed": 1 }
{ "type": "choice", "id": "q3", "actor": "5", "question": "...", "options": [{ "value": "a", "weight": 1 }] }
{ "type": "chosen", "id": "q3", "value": "a", "at": 1600 }
{ "type": "operator", "action": "restart", "application": "shop", "at": 5000, "cause": "s50", "from": 0, "actors": ["1"] }
{ "type": "data", "actor": "8589934593", "step": "s45", "at": 1500, "variables": { "charges": 2 }, "changed": ["charges"] }
{ "type": "world" }
```

- A step's `cause` is the step that sent the event it took (absent for a person's or the host's input), and `message` is the id of that send; `sends[].target` is the actor the send reaches in this host (the link actor for a relayed send), absent when it leaves the host. With them the UI draws a message from the step that sent it to the step that took it.
- `choice` is a question the chooser passes to a person (the person strategy, or a driver a person took over); `actor` is the one that asked. While it is open, `/api/commands` lists one `choice.answer` `{ id, value }` per option (group `choices`), and once anyone answers, the stream sends `chosen`, so every open UI drops the question.
- An `observation` of kind `lost` from a link's actor is an answer that link lost; the UI ends the message there.
- A link's actor (the link's `actor`) has the link's id as its `group`, and a link's id may be a part's name too (link `site` to processor `site`): the UI tells a link's actors from the part's by the link's `actor`, and resolves a `from` that is an actor's name or a prefix (`phone.*`) to the part of the actors it names.
- `data` is an actor's data model (`host.actorContext`: each `<data>` and its value, in the chart's order) after a settle in which a step touched it and the value changed: `step` the actor's last step of that settle, `changed` the names whose value differs from the last `data`. `/api/world`'s `actors` carry their last `variables`, so a UI that connects later starts from them. Only `verify server` reads data; `verify fuzz` does not.
- A `finding` also carries `explanation`: the steps `verify fuzz` prints for it, oldest first, each `{ step, at, actor, event?, cause?, from?, text, assigned? }` (`text` the printed line, `from` the actor of its cause, `assigned` the variables that step changed, when the server read them), and `earlier`, the count of older steps left out. With data on, a finding is streamed after the data of its settle. `/api/world`'s `findings` are the run's findings so far, and `kept` the world's kept findings `{ id, promise, key, message, at }`; the command `finding.open` `{ id }` (group `findings`) replays one in a new simulation, paused at its finding, then a `world` event.
- `driver.act` `{ actor, value }` (group `drivers`): a person answers a driver's last question to the chooser in its place, with one of the options the driver offered (its first, doing nothing, is left out); the title is the driver's name and the option's values (`phone.writer: publish orders`).
- A `finding`'s `path` is every step it depends on, oldest first, by the rule `verify fuzz` explains with (a step depends on its cause and on its actor's previous step), computed by the server from the steps it keeps (the last 50,000). The UI lights these steps, their actors and their links when the finding is selected; it derives no cause of its own.
- `world` tells the UI to read `/api/world` again: after a rewind, or when the world was loaded anew.
- `operator` is an operator's action done (above), `cause` the driver's step that asked: `restart` with `from` (the snapshot's time, `null` for none) and `actors` (the sessions restored), `rebuild`, `deploy` with `versions` and `migrated`, `snapshot` with `at`. A restart from a snapshot first sends `ended` for each of the application's actors, then `actor` for each one restored, with its `configuration`. A deploy's upgrade step is not in the core's trace yet (tinyactors:tinyactors:21).
- A step's `id` is its macrostep span's id in the core's trace (16 hex digits; a host the operator restored or rebuilt makes its actors' ids again, so a repeated one gets `-2`, `-3`, ...), and a send's `id` is its microstep span's id and its place there (`<span>.<n>`): ids are the trace's, so they are the same in every replay of the seed and journal. A step's `cause` is the step its macrostep span's parent belongs to: the trace context crosses every send, the relay's both ways, so a link's `link.request` step is caused by the application's step that sent, and the answer's step by the link's step that answered (open question 3: yes). A failure's is the link's step (above).
- The server fills, beyond the sketch above: `/api/world`'s `system`, each application's `system` and `charts`, each chart's `group`, each actor's `name`, each processor's `type`, each link's `chart`, and `unconnected` (above); an `actor` event's `name` and `at`. It does not send `choice` yet (no chooser asks a person).
- The commands: `link.condition` `{ link, condition }`, `driver.send` `{ actor, event, data? }` (the events the driver's configuration accepts, from `tinyactors states` and `transitions`), `clock.pause`, `clock.run` `{ speed }`, `clock.next` (to the next deadline), `rewind` `{ at, before }` (a new simulation of the same seed with the journal's inputs before index `before` replayed and its clock moved to `at`; `{ at: 0, before: 0 }` starts again; then a `world` event). There is no step of one macrostep: a host runs every macrostep that is due in a turn. The clock only moves deadline by deadline, so every run of a seed and journal takes the same steps.

A command is `{ "name": "link.condition", "args": { "link": "plugin>server", "condition": "down" }, "icon": "wifi-off", "group": "links", "title": "plugin to server: down", "target": "7" }`: `icon` a Lucide name, `title` the palette's text, `target` the actor it acts on (the palette offers a selected body's commands first, and the picture animates there). `POST /api/command` answers `{ "ok": true }` or `{ "ok": false, "error": "..." }`.

## The visualization

What the user asked for, in their words: an infinite canvas with shaders; actors are planets or stars; zooming in semantically goes a level lower to their child states, until the lowest level; scxmljs (`@tinyactors/scxmljs`, https://scxmljs.tinyactors.dev) for overlays; web components and import maps; Lucide icons (`lucide-static`); icons and visual hierarchy to communicate and guide focus; think of z layers and time, and animate actions when they become relevant; a command palette for every fault and action. Cause and effect must be visible at every zoom level: a message travels from the step that sent it, a lost answer visibly ends at its link.

Since then, also in the user's words: zoom goes down to the chart on the canvas (states as boxes laid out by scxmljs, transitions as paths that light up when a step takes them); the chart's own names show (state ids, actor and part names, event names on transitions and messages), scaled with zoom so the level in focus reads and the others fade, with icons only for kinds and conditions and no invented text; Verify's own actors sit on a quieter layer; a finding shows its cause; touch is first class (pointer events, one finger pans, pinch zooms, tap selects, a long press or two-finger tap shows what hover shows, targets of at least 44 px on a phone).

## Working here

- Commit small working increments to `main` and push them (rebase, never merge). Scope `feat(verify)`, `fix(verify)`. Several agents push here at once: `git pull --rebase` before you push, and never undo another agent's work.
- Before writing a piece, look for one that exists: `@tinyactors/node` (`tinyactors-napi/index.d.ts`, `docs/guide/`), the core's command (`tinyactors-core/docs/cli.md`: `graph`, `path`, `lint`, `events`), scxmljs (`/home/user/workspace/repos/scxmljs/docs/` when checked out, or the package's `dist/*.d.ts`). Build what is missing as a small named piece, and make the feature a composition of pieces.
- Fix the problems you find in Verify even when they are outside your task. When the fix is in another agent's files, say so in your report.
- UI work is done when you have looked at it: screenshots with `agent-browser` at 2x of each state you changed, inspected, embedded in your report.
- `mise run test` here and `mise run check-acronyms` at the root pass before each commit.
- `mise run deploy` publishes the current tree to https://ta-verify.exe.xyz (it needs `EXE_API_KEY`, which it gets through fnox). Deploy whenever there is something to look at.
- Prose here follows the root `AGENTS.md`; XML is read and transformed with `sxml`, never grep or hand edits of generated XML.
