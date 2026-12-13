# tinyactors-verify

Verify simulates, fuzzes and shows any tinyactors application. The design is [docs/proposals/verify.md](../docs/proposals/verify.md); read it first. Its one idea: **every part of the verification runtime is a statechart.** World processors (the services an application talks to, with state), drivers (people and operators), monitors (promises), links (one per connection: up, down, slow, failing, losing answers, duplicating, reordering), the chooser (every choice) and the episode are charts on the `ecmascript` datamodel, run by Verify's own host beside the application's charts. From one application's point of view another application is just an I/O processor at the end of a link. Code stays small and generic: the host setup, one relay processor, storage, adapters to live systems, the server and the rendering.

This file is the contract the parts are built to. When you need to change it, change it here in the same commit, and say so in your report.

## Layout

- `bin/verify.mjs`: the command. `verify server <world> [--host H] [--port P]` serves the UI and the protocol below for one world. `verify fuzz <world> [--seed N] [--budget MS]` runs episodes with the sampling chooser and prints findings as text (the agent's loop).
- `src/`: the code. Loading a world, the host, the relay, turning the core's trace into steps, the server.
- `charts/`: Verify's own runtime charts (link, chooser strategies, episode, the boundary monitors), SCXML on `ecmascript`.
- `worlds/<name>/`: a world. `worlds/obsidian/` is the first: the Obsidian plugin publishing to tinyactors.dev through tinyactors-support's news charts.
- `ui/`: the visualization, served as files: web components, an import map, no bundler, no framework.
- `test/*.test.mjs`: node's test runner (`mise run test`).
- `mise/tasks/`: `test`, `deploy` (Ruby file tasks; `mise/verify.rb` holds what they share).

## Loading an application: the world file

An application is loaded into Verify, unchanged, through a world file, `worlds/<name>/world.xml`, in the namespace `https://tinyactors.dev/ns/verify` (prefix `v`). It names the applications' charts by path (a directory of `.scxml`, a system manifest, or a compiled `.tai` image), relative to the world file, and the charts that surround them. A sketch, to be made exact by whoever builds the loader:

```xml
<world xmlns="https://tinyactors.dev/ns/verify" name="obsidian">
  <application name="plugin" src="../../../tinyactors-support/obsidian/charts/"/>
  <application name="server" src="../../../tinyactors-support/charts/newsroom.scxml ..."/>
  <processor type="site" chart="site.scxml"/>          <!-- a world processor: a chart with state -->
  <link from="plugin" type="http" to="server"/>         <!-- another application as the far end -->
  <driver chart="writer.scxml" count="2"/>
  <monitor chart="live-at-revision.scxml"/>
</world>
```

Every `<send type>` the loaded charts use must end at a processor chart or another application; the loader reports the ones that do not before running. Metadata that tunes the picture or the simulation goes in the same file, reusing the HTML and SVG namespaces where they already have the word (an `svg:` shape or colour for an actor's body, `html:title` for a hover text, a Lucide icon name for a kind of actor). Define the vocabulary where it is first needed and list it in `ui/README.md`.

## The runtime's messages

All of these are events between actors in one host. Names and fields here are the starting contract.

- **Relay.** A send of type `T` from an application actor goes to the relay processor, which sends `link.request` `{ id, from, type, event, data }` to the link actor of that connection. The link answers the relay with `link.answer` `{ id, event, data }` or `link.fail` `{ id }`, and the relay calls `send.answer()` or `send.fail()`. Nothing else in code decides an outcome.
- **Link.** Holds the connection's condition (`up`, `down`, `slow`, `failing`, `lossy`, `duplicating`, `reordering`), set by `link.condition` `{ condition }` from a person, a driver or the episode. Per request it asks the chooser which outcome its condition allows, then forwards the request to the far end as the original event with the original data, and treats the far end's answer as the outcome says (deliver, drop, delay, duplicate, reorder).
- **World processor.** Receives the original event, decides from its state, and answers the link with `world.answer` `{ id, event, data }`. It reports what a person could see as `observation` `{ kind, key, ... }` to the monitors.
- **Chooser.** One actor named `chooser`. `choose` `{ question, options: [{ value, weight }] }` is answered to the asker with `chosen` `{ question, value }`. The strategy is the chooser's chart: sampling (seeded), person (asks the UI through the relay and waits), replay (from a journal).
- **Monitors** receive observations and report `finding` `{ promise, key, message }`.

## The server's protocol

`verify server` serves `ui/` at `/`, the packages the UI imports at `/vendor/<package>/...` (from `node_modules`, so the import map points there), and:

- `GET /api/health`: `{ "ok": true, "world": name }`.
- `GET /api/world`: the topology: applications, processors, links with their conditions, drivers, monitors, and every chart's SCXML source and name, so the UI can draw any chart with scxmljs.
- `GET /api/stream`: server-sent events, one JSON object each: `step` (one macrostep: actor, chart, event, states exited and entered, transitions taken, sends with their targets, the causing step), `link` (a condition changed), `observation`, `finding`, `clock` (`{ now, running, speed }`), `choice` (a question for a person).
- `GET /api/commands`: every action a person can take now, each `{ name, args, icon, group }`: each link's conditions, each driver's accepted events, time (pause, step, run, fast, next timer), rewind. The command palette is built from this list, so a new fault appears in it without UI changes.
- `POST /api/command` `{ name, args }`: does one of them.

## The visualization

What the user asked for, in their words: an infinite canvas with shaders; actors are planets or stars; zooming in semantically goes a level lower to their child states, until the lowest level; scxmljs (`@tinyactors/scxmljs`, https://scxmljs.tinyactors.dev) for overlays; web components and import maps; Lucide icons (`lucide-static`); no text or labels by default, but icons and visual hierarchy to communicate and guide focus; think of z layers and time, and animate actions when they become relevant; a command palette for every fault and action. Cause and effect must be visible at every zoom level: a message travels from the step that sent it, a lost answer visibly ends at its link.

## Working here

- Commit small working increments to `main` and push them (rebase, never merge). Scope `feat(verify)`, `fix(verify)`. Several agents push here at once: `git pull --rebase` before you push, and never undo another agent's work.
- Before writing a piece, look for one that exists: `@tinyactors/node` (`tinyactors-napi/index.d.ts`, `docs/guide/`), the core's command (`tinyactors-core/docs/cli.md`: `graph`, `path`, `lint`, `events`), scxmljs (`/home/user/workspace/repos/scxmljs/docs/` when checked out, or the package's `dist/*.d.ts`). Build what is missing as a small named piece, and make the feature a composition of pieces.
- Fix the problems you find in Verify even when they are outside your task. When the fix is in another agent's files, say so in your report.
- UI work is done when you have looked at it: screenshots with `agent-browser` at 2x of each state you changed, inspected, embedded in your report.
- `mise run test` here and `mise run check-acronyms` at the root pass before each commit.
- `mise run deploy` publishes the current tree to https://ta-verify.exe.xyz (it needs `EXE_API_KEY`, which it gets through fnox). Deploy whenever there is something to look at.
- Prose here follows the root `AGENTS.md`; XML is read and transformed with `sxml`, never grep or hand edits of generated XML.
