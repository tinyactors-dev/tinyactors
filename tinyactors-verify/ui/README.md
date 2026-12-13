# Verify's picture

The visualization `verify server` serves at `/`: web components, an import map, no bundler. It reads the protocol in [../AGENTS.md](../AGENTS.md) ("The server's protocol") and nothing else.

## Running it

`mise install`, then `node bin/verify.mjs server test/worlds/shop/lossy.xml` in `tinyactors-verify`: the shop's order is charged twice when the payments link loses an answer.

## What you see

Names are the chart's and the world's own: part names on stars, actor names on planets, state ids in the chart's boxes, event names on transitions and messages, link ids on their badges. They scale with zoom, so the level in focus reads and the levels around it fade. Icons say only what a name cannot: a part's kind, a link's condition, a final or history state.

| Zoom | Shows |
|---|---|
| systems | each part (application, world processor, driver, monitor) as a star; links between them with their condition as an icon, colour and line pattern |
| actors | each actor as a planet in orbit around its part; messages fly from the step that sent them to the step that took them; a timer is an arc closing around its actor; an answer a link loses (its `lost` observation) bursts on the link; Verify's own actors (the chooser, the episode, the boundary monitors) sit smaller and dimmer below the world's and come forward while they act; an actor that ended stays, dimmed |
| states | the actor nearest the centre (or the selected one) opens into its chart on the canvas, laid out by scxmljs's `layoutChart`: every state a box, the active ones lit, every transition a path that lights up and carries a light when a step takes it |

- A step is shown one flight after the step that caused it, so a chain the simulation takes in one instant plays out as cause and effect.
- A finding rings red on the monitor and the actor that reported it, and a red diamond marks it on the timeline. The findings button shows its cause: the steps of its `path` (computed by the server) ring gold on the timeline, the actors and links on it glow, the rest steps back, and gold curves join them in order. Press it again, or Escape, to leave.
- A question for a person (a `choice`) shows as an amber mark on the actor that asks it; a click offers its answers in the palette.
- ⌘K, Ctrl+K or `/` opens the command palette (every command of `/api/commands`), grouped by the link, actor or question each command acts on; a click on a link's badge opens it with that link's faults first. Escape goes up a level.
- The timeline shows the last half minute: a lane per part, a dot per step, a bar where a link's condition changed, a tick every 5 s of simulated time; hover for the seconds.

## Touch

Every gesture is a pointer event, so a mouse, a pen and a finger do the same: one finger pans, two pinch to zoom, a tap selects and goes in. A long press or a two-finger tap shows what hovering shows. On a phone the palette is a sheet at the bottom, the timeline wraps under its buttons, and every target is at least 44 px.

## Metadata

The world file may tune the picture with attributes on `<application>`, `<processor>`, `<driver>`, `<monitor>` and `<link>`. `/api/world` hands them to the UI as `meta`, keyed by prefix.

| Attribute | On | Means |
|---|---|---|
| `v:icon` | a part, a link | the Lucide icon (a name from lucide.dev) for it. Without it a part gets its kind's icon |
| `svg:fill` | a part | its colour (any CSS colour) |
| `html:title` | a part, a link | the text on hover, in place of its name |

`v` is `https://tinyactors.dev/ns/verify`, `svg` is `http://www.w3.org/2000/svg` and `html` is `http://www.w3.org/1999/xhtml`.

## Pieces

`components/`: `verify-app` (puts them together), `verify-canvas` (camera, levels, the frame loop), `verify-sky` (the WebGL shader), `verify-wires`, `verify-body`, `verify-link`, `verify-messages`, `verify-state`, `verify-palette`, `verify-timeline`, `verify-icon`. `lib/`: `store` (the protocol), `theater` (when each step is shown), `scene` and `layout` (where things are), `camera`, `charts` (scxmljs models of each actor's chart), `icons`, `colors`.
