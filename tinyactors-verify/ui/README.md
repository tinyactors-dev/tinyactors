# Verify's picture

The visualization `verify server` serves at `/`: web components, an import map, no bundler. It reads the protocol in [../AGENTS.md](../AGENTS.md) ("The server's protocol") and nothing else.

## Running it

`mise install`, then `node bin/verify.mjs server test/worlds/shop/lossy.xml` in `tinyactors-verify`: the shop's order is charged twice when the payments link loses an answer.

## What you see

Nothing is labelled by default; a name shows on hover, and the whole chart with its names opens on request.

| Zoom | Shows |
|---|---|
| systems | each part (application, world processor, driver, monitor) as a star; links between them with their condition as an icon, colour and line pattern |
| actors | each actor as a planet in orbit around its part, its icon the state it is in; messages fly from the step that sent them to the step that took them; a timer is an arc closing around its actor; an answer a link loses (its `lost` observation) bursts on the link; Verify's own bookkeeping (the episode, the boundary monitors) flies faint; an actor that ended stays, dimmed, in the state it ended in |
| states | the actor nearest the centre (or the selected one): its states as moons, the active ones lit, a compound state opening into its children as you zoom further |

- A step is shown one flight after the step that caused it, so a chain the simulation takes in one instant plays out as cause and effect.
- A finding rings red on the monitor and the actor that reported it, and a red diamond marks it on the timeline.
- A question for a person (a `choice`) shows as an amber mark on the actor that asks it; a click offers its answers in the palette.
- ⌘K, Ctrl+K or `/` opens the command palette (every command of `/api/commands`); a click on a link's badge opens it with that link's faults first. `C` opens the focused actor's chart (scxmljs's `<scxml-view>`, fed the stream's steps); Escape goes up a level.
- The timeline shows the last half minute: a lane per part, a dot per step, a bar where a link's condition changed, a tick every 5 s of simulated time; hover for the seconds.

## Metadata

The world file may tune the picture with attributes on `<application>`, `<processor>`, `<driver>`, `<monitor>` and `<link>`, and on a chart's `<state>`. `/api/world` hands them to the UI as `meta`, keyed by prefix.

| Attribute | On | Means |
|---|---|---|
| `v:icon` | a part, a link, a `<state>` | the Lucide icon (a name from lucide.dev) for it. Without it a part gets its kind's icon, and a state one from words in its id |
| `svg:fill` | a part | its colour (any CSS colour) |
| `html:title` | a part, a link | the text on hover, in place of its name |

`v` is `https://tinyactors.dev/ns/verify`, `svg` is `http://www.w3.org/2000/svg` and `html` is `http://www.w3.org/1999/xhtml`.

## Pieces

`components/`: `verify-app` (puts them together), `verify-canvas` (camera, levels, the frame loop), `verify-sky` (the WebGL shader), `verify-wires`, `verify-body`, `verify-link`, `verify-messages`, `verify-chart`, `verify-palette`, `verify-timeline`, `verify-icon`. `lib/`: `store` (the protocol), `theater` (when each step is shown), `scene` and `layout` (where things are), `camera`, `charts` (scxmljs models and the mirror session), `icons`, `colors`.
