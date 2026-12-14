# Monitor subscriptions

A monitor checks a promise about events from named parts of a world.
The shop fixture checks that a card is charged only once.

```xml
<monitor name="charged-once" chart="world/charged-once.scxml" watches="payments">
  <subscribe from="payments" events="charged"/>
</monitor>
```

Each monitor needs at least one subscription. Use the name of a processor,
driver or live observer in `from`. A driver with multiple instances uses its
declared part name. Library applications publish as `library`. List exact
event names separated by spaces in `events`. Repeat the element for another
source. Overlapping subscriptions deliver an event once per monitor.
`watches` controls the picture independently of delivery.

## Publish a fact

Verify passes each publisher its part name in `observationSource` and the
episode address in `episode`. Declare both in the publisher's datamodel.

```xml
<data id="episode" expr="null"/>
<data id="observationSource" expr="null"/>
```

Inside the transition that records a charge, send the fact to the episode.

```xml
<send targetexpr="episode" event="observation">
  <content expr="({ source: observationSource, kind: 'charged', key: 'card', count: charges })"/>
</send>
```

The source identifies the publisher. Pass it along when a child publishes
on its parent's behalf, as the attachment gateway does for exchanges.
The key correlates related facts across steps. In library code use
`observe({ kind: 'charged', key: 'card', count: charges })`.

## Check the promise

The episode records the observation for the timeline and sends the monitor
an event named by `kind`. Its payload retains the source, kind, key and all
domain fields. Use ordinary SCXML transitions, guards and timers. The
monitor declares `episode` to report findings.

```xml
<transition event="charged" cond="_event.data.count &gt; 1" target="broken">
  <send targetexpr="episode" event="finding">
    <content expr="({ promise: 'charged-once', key: _event.data.key, message: 'Charged twice' })"/>
  </send>
</transition>
```

The same monitor can run in a simulation, a fuzz search or a live watch.
For example, the Support world's `news` observer translates live steps
into publication events. The same one-build monitor receives these events
from the writers and site in the Obsidian simulation. Subscribe to the
observer's name in the live world.

The fuzz report counts each observation when the episode receives it.
A subscription needs a matching transition to count as a reader, even
if its guard never passes. A world can document events intended only
for display with `<picture observations="..." reason="..."/>`.

To migrate a monitor, add subscriptions, supply the source in each
publisher, and move kind checks from guards into transition event names.
Keep guards on the domain fields. In direct monitor tests send the native
event. Tests of delivery should send the observation through the episode.
