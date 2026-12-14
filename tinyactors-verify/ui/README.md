# Verify's picture

The visualization `verify server` serves at `/`: web components, an import map, no bundler. It reads the protocol in [../AGENTS.md](../AGENTS.md) ("The server's protocol") and nothing else.

## Running it

`mise install`, then `node bin/verify.mjs server test/worlds/shop/lossy.xml` in `tinyactors-verify`: the shop's order is charged twice when the payments link loses an answer.

## Following a run

Space opens with a galaxy per observed system. Tap its center to focus
it, or select a glowing group to expand its members. Each repository
in Live has a session number to avoid exposing private names. Monitors
sit in the HUD. Waterfall moves planets into lanes on the same canvas.
Back to space restores the galaxies. Select a participant
for structured values and recent events. Live requests a fresh reading
from Support on selection or Refresh. Last observed state comes from
traces and remains available when a current reading is unavailable.

Overview groups people and application actors by device or service.
`v:highlight="notes running edits"` names important variables and includes
a processor in the overview. Put the promise in a monitor’s `html:title`.
A green indicator means the monitor is present. The count is findings.

In Simulation, open Faults before acting. A one-time outcome applies to
the next request matching the connection and optional event. Persistent
conditions instead sample their outcomes. A world processor can declare
a `scenario.*` transition for a service decision such as rejecting the next
sign-in. In the Obsidian simulation, tap the phone Writer and choose **Write orders**.
Select **Publish orders** above the waterfall, then **Server copy** to
read the recorded note. A write is local until publication. Direct actions
pause the clock. Use Run to advance delayed requests and retries.
**Choose at next turn** advances to the driver's next question. While
the driver waits, its buttons answer with the exact choices it offered.
Use **Return control** to let it choose again.
Answering opens Waterfall. Select a step to follow its cause, or reveal
internals. The display shows the latest 250 matching steps.

Fuzzer runs seeded ten-minute episodes with the sampling chooser and all
drivers at 100×, pausing on a finding or every 20 episodes. Keep a finding
to shrink it for regression testing. The CLI runs the full search campaign.
Live is a read-only watch. Each source keeps its own clock and trace.

## Infrastructure

Names are the chart's and the world's own: part names on stars, actor names on planets, state ids on the moons, event names on transitions and messages, link ids on their badges. They scale with zoom, so the level in focus reads and the levels around it fade. Icons say only what a name cannot: a part's kind, a link's condition, a final or history state.

| Zoom | Shows |
|---|---|
| systems | the system as a person would draw it: each device a place (its person beside its application, the device's own services smaller under them), the services the devices call between them and the server, what only the server uses beyond it, the people who act on the server above it; promises small by what they watch, Verify's own below. Parts of one `v:group` are one star with one link per caller. What has not acted lately recedes; a promise lights only when broken. Links carry their condition as an icon, colour and line pattern; a device's own service's links show from the actors level on, unless their condition changed |
| actors | each actor as a planet in orbit around its part; messages fly from the step that sent them to the step that took them; a timer is an arc closing around its actor; an answer a link loses (its `lost` observation) bursts on the link; Verify's own actors (the chooser, the episode, the boundary monitors) sit smaller and dimmer below the world's and come forward while they act; an actor that ended stays, dimmed |
| states | orbits all the way down: an actor's top-level states are moons of its planet, a compound state's children moons of that moon, down to the atomic states; a parallel state's regions are dashed rings of their own, final and history states carry their icon. The active configuration is lit at every depth. A transition is a path between two bodies, around the body they both orbit; it lights when a step takes it and its event's name travels along it. Zoom is continuous, and only the level in focus and the one above it read |

- A step is shown one flight after the step that caused it, so a chain the simulation takes in one instant plays out as cause and effect.
- An actor's data sits beside its body: a collection as keyed chips with each item's revision or status, a scalar as its value; a value that changed pulses. A tap opens the whole value as a tree.
- A tap acts on the thing tapped. A link: its conditions in a ring around it. A driver opens its simulation actions or outstanding question. The clock: run, faster, next timer, start again. People and links beckon until the first action.
- A finding rings red on the monitor and the actor that reported it, and a red diamond marks it on the timeline. The findings button (it beckons while only a kept finding exists, and replays it) opens the finding as a story, built from its `story`: first the contradiction, the two facts the promise judged side by side with who saw each; then the decision, the step that drew the wrong conclusion with its guard, the values the guard read and the other ways out of that state; then the moments of the run in order, one lane per place (phone, desktop, server, site), each exchange through a link one item with its answer, the chosen faults loudest and the rest folded. Revisions read as the version a device pressed. A tap on a moment or item moves the canvas there and lights the path up to it; play tells it moment by moment; a person's choice offers to act in their place. Raw data is behind "raw".
- A question for a person (a `choice`) shows as an amber mark on the actor that asks it; a click offers its answers in the palette.
- ⌘K, Ctrl+K or `/` opens the command palette (every command of `/api/commands`), grouped by the link, actor or question each command acts on; a click on a link's badge opens it with that link's faults first. Escape goes up a level.
- C (or the chart button beside the clock, while an actor is selected) opens the chart of the actor in focus (the selected one, else the one a story tells) as scxmljs's `<scxml-view>`, beside the canvas: its active states are the actor's, and each step the picture shows or a story tells lights its transition there. C again or Escape closes it.
- The step button (`clock.step`) runs one turn of the host and plays it in waves by cause, a beat apart, each step's message flying from its cause; it waits until the turn has played. An input mid-turn shows the rest of the turn at once: it has already happened.
- In watch mode (`verify watch`) the same picture shows live systems; observers sit with Verify's own actors.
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
| `v:group` | a processor | the name of the one thing several processors are, seen from several callers (`v:group="api"` on each device's gateway to the same HTTP API): the picture draws them as one star, with one link per caller. Leave it off parts that are really separate (each device's vault) |
| `v:key` | a part | which field keys the items of a collection, as `variable=field` pairs separated by spaces (`v:key="files=slug live=slug"`). Without it the first of `id`, `slug`, `key`, `name`, `path`, `sha`, `commit` a record has, else its key in the object or its place in the array |

`v` is `https://tinyactors.dev/ns/verify`, `svg` is `http://www.w3.org/2000/svg` and `html` is `http://www.w3.org/1999/xhtml`.

## Pieces

`components/`: `verify-app` (puts them together), `verify-canvas` (camera, levels, the frame loop), `verify-sky` (the WebGL shader), `verify-wires`, `verify-body`, `verify-link`, `verify-messages`, `verify-data` (what a body holds), `verify-inspector` (its whole value), `verify-actions` (what a tap can do), `verify-story` (a finding told), `verify-chart` (an actor's whole chart), `verify-palette`, `verify-timeline`, `verify-icon`. `lib/`: `store` (the protocol), `theater` (when each step is shown), `scene` and `layout` (where things are), `camera`, `charts` (scxmljs models of each actor's chart), `orbits` (a chart's states as nested moons), `labels` (names placed so none collide), `values` (data as keyed things), `icons`, `colors`. `examples/checkout/` is a world of a deep chart with a parallel state, for the orbits.

## Exploring and documenting a chart

Tap a planet to inspect it or double-tap to open its state orbit. The
inspector also offers **Explore states**. Lit moons mark the active
configuration. Tap a moon for its rules, or double-tap a compound state
to explore its children. Back climbs one level. State exploration needs
the chart source. Opening a form beside a transition in Simulation only
sends the event when you submit it.

The server loads optional `presentation.json` beside the world XML and
includes it as `presentation` in `/api/world`. Each system
uses its live host ID or simulation application name. Each chart uses
its declared name. An example for a state named `ready` follows.

```json
{
  "systems": { "shop": "<p>Follow a purchase from <strong>cart</strong> to delivery.</p>" },
  "charts": {
    "order": {
      "title": "Purchase", "plural": "Purchases",
      "states": { "ready": "<p>The customer can check out.</p>" },
      "transitions": { "ready/0": "<p>Begin checkout.</p>" },
      "guards": { "ready/0": "<p>The cart must contain an item.</p>" },
      "actions": { "ready/0/0": "<p>Reserve the selected items.</p>" }
    }
  }
}
```

Keys use zero-based document order. Count direct transitions of each
state, then direct actions within each transition. Entry and exit actions
use `ready/entry/0` and `ready/exit/0`. Review keys when reordering rules.
Supported HTML tags are `p`, `strong`, `em`, `code`, `ol`, `ul`, `li` and
`br`, without attributes. Other markup displays as text. Each documented
element gets a Lucide question mark. The files are public to viewers,
so keep secrets and private names out of the copy.

## Shortcuts and receipts

Without presentation metadata, actors use chart names and all offered
events remain available through Actions. Set a chart's `title` and
`plural` to change the labels for an individual and a group. Live
identities use only the chart label and session number.

A driver's optional `controls` entry in `charts` can offer shortcuts.
For example, the following configuration opens a form for `cart.add`
and offers a checkout button per cart, except those already in flight.

```json
{
  "title": "Shopping carts",
  "hint": "Choose a cart to check out.",
  "compose": "cart.add",
  "parameter": "cartID",
  "buttons": [{
    "event": "checkout", "label": "Check out", "items": "carts",
    "exclude": "inFlight", "icon": "send",
    "receipt": {
      "start": "requested", "match": "attemptID", "pending": "Waiting for payment",
      "record": { "kind": "invoice", "label": "View invoice" },
      "stages": [{ "kind": "invoice", "where": { "paid": true }, "label": "Paid" }]
    }
  }]
}
```

`items` selects a string list or map in the driver data. Each shortcut
passes its key under `parameter`. Set `savedIn` and `success` to confirm
a local change and `next` to offer a follow-up event for the same key.
For an asynchronous receipt, `start` identifies an observation from
this driver. Later observations need the same key and, when specified,
the same `match` value. The first matching stage supplies the message.
`end` and `result` select the driver's final observation and result field.
`record` opens a structured view. Set `format` to `markdown` and `field`
to a text field for a document preview. See the publishing example in
`worlds/obsidian/presentation.json`.

A top-level `story` can explain identities in a finding. `identities`
lists the reference fields to show on story rows. `entity.id` names a
field identifying an observed value, `origin` the observation kind that
introduced it, and `source` the field identifying its producer. Optional
`members` and `memberID` identify parts of a composite value. For a
`stored` observation, a matching `compare` field links a derived value
to the original producer under `match`. The story keeps the attribution
without duplicating the compared content. `facts` maps observation kinds
to labels and optional keyed collections. `omit` affects compact display
only and never redacts the underlying trace.

## Custom simulation inputs

Select the phone Writer and **Write a note**. Use an example
or enter a slug, title, description and body. Reset restores defaults.
Write saves on the selected device. Use the waterfall's Publish button
to send the note to the simulated server, then Server copy to read it.
The writer fills omitted text from its fixture. Plain text gets an
introductory paragraph and a Details heading for the publisher.

**More actions** lists the driver's other named events. You can also
open forms beside the corresponding transitions in the state view.
Each form sends the selected event with its own data. For example,
`note.write` accepts note content and `note.publish` takes just a slug.
In the waterfall, monitor transitions use the observed domain event name.

An optional `actions.json` next to the world XML can provide schemas.
The outer keys of `events` are chart names, then event names. The event
must belong to the chart. This example gives the customer chart a checkout form.

```json
{
  "documents": {
    "quantities.json": {
      "$defs": {
        "quantity": { "type": "integer", "minimum": 1, "maximum": 20 }
      }
    }
  },
  "events": {
    "customer": {
      "checkout": {
        "type": "object",
        "title": "Check out",
        "properties": {
          "quantity": { "$ref": "quantities.json#/$defs/quantity" },
          "gift": { "type": "boolean", "default": false }
        },
        "required": ["quantity"],
        "additionalProperties": false,
        "examples": [{ "quantity": 2, "gift": true }]
      }
    }
  }
}
```

Use local JSON Pointers, including `#/$defs/name`, or named documents
in the registry. Remote URLs are never fetched. Forms support nested
records, arrays, typed extra properties, enumerations, defaults, named
alternatives with `oneOf` or `anyOf`, and lazy optional recursive fields.
Use `x-exampleLabels` for example button titles, `x-widget: textarea` for long text and `x-valuesFrom` to suggest
keys from a driver variable. The form supplies constant values.
Internal event schemas use `x-internal: true` to put them under
Internal events. The server uses Ajv for the full schema validation.
An undeclared driver event has an open object form. A schema describes
inputs only. The receiving chart decides how to use them.

## Live snapshots

Mark a connected application with `v:readable="true"` in the trusted
world definition when the private snapshot provider can read it.
The viewer uses the resulting list of systems to request current state
when an actor is selected. Trace traffic alone does not grant access.
