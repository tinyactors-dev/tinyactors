# Monitor subscriptions

A monitor checks a promise about named parts of a world. Start with a
fact the system already exposes. In the shop fixture the payment service
increments a counter whenever it charges a card. Verify can watch that
counter without changing the service.

```xml
<monitor name="charged-once" chart="world/charged-once.scxml" watches="payments">
  <subscribe from="payments" on="change" data="charges" as="charged"/>
</monitor>
```

The monitor receives a native SCXML event named `charged`. Its payload
includes `before` and `after`, the variable name in `key`, and the source
and actor. The monitor can use ordinary guards, timers and states.

```xml
<transition event="charged" cond="_event.data.after &gt; 1" target="broken">
  <send type="verify" event="finding">
    <content expr="({ promise: 'charged-once', key: 'card', message: 'Charged twice' })"/>
  </send>
</transition>
```

Choose a stable finding key for the business object that broke the promise.
Verify uses the promise and key to recognize the same failure across runs.

## Choose a source

Each monitor needs at least one subscription. Repeat the element for
another source. A driver with multiple instances uses its declared part
name. Library applications publish as `library`. The optional `watches`
attribute controls the picture independently of delivery.

- Use `on="change"` for a variable. Set `data` to its name and `as` to
  the event the monitor should receive.
- Use `on="receive"` or `on="send"` for messages. Specify the event
  names in `events`, separated by spaces. Use `as` to give the monitor
  a domain-specific name. Prefer the receiver when the monitor needs
  the payload of an ordinary SCXML message.
- Use `on="enter"` or `on="exit"` with `states` to follow state changes.
- Use `on="lifecycle"` with `events` to watch `spawned`, `ended`, `crash`,
  `restart`, `rebuild`, `deploy` or `snapshot`. For example,
  `<subscribe from="shop" on="lifecycle" events="restart crash"/>`
  watches the two host operations.
- Omit `on` to listen for published domain events.

For example, the signed-in monitor listens to a device's existing
settings report. Its guard reads the reported state from `_event.data.state`
and distinguishes devices by `_event.data.source`.

```xml
<subscribe from="phone.browser" on="receive" events="report" as="signed"/>
```

Receiving a request establishes that it arrived. In the attachment
world the store handles every `blob.delete` by removing the key
unconditionally, so that receipt also identifies the deletion. When
a request can be refused, watch a success response, state change or
published outcome to establish that the operation succeeded.

## Inspect current state

When a monitor needs context beyond the triggering fact it can request
an actor's current state. Supply the actor name or ID. The response has
the same event name as the request.

```xml
<transition event="recheck">
  <send type="inspect" event="checked">
    <param name="actor" expr="'printer'"/>
  </send>
</transition>
<transition event="checked" cond="_event.data.unavailable" target="waiting"/>
<transition event="checked" cond="_event.data.variables.tickets &gt; 1" target="broken"/>
```

A successful response contains `actor`, `name`, `variables` and
`configuration`. Handle `unavailable` first because an actor may have ended.
Inspection reads the state when Verify services the request. To judge a
specific change use the subscription's `before` and `after` instead.

## Publish a derived fact

Some facts need information from several fields or a lookup local to
the actor. The attachment store resolves a temporary URL to the key of
the blob it actually served.

```xml
<send type="publish" event="served">
  <content expr="({ key: links[_event.data.url] })"/>
</send>
```

The matching monitor declares `<subscribe from="blobs" events="served"/>`
and handles `<transition event="served">`. Verify supplies the source.
A child exchange publishes on behalf of its gateway. Library code can use
`observe({ kind: 'told', key: 'count', asked, n })`.

## Live systems and simulation

The same monitor can run in a simulation, a fuzz search or a live watch.
The Support world's `news` observer translates live steps into publication
events. The one-build monitor receives these events from the writers and
site in the Obsidian simulation. Subscribe to the observer's name in the
live world.

The fuzz report checks for observations with no reader. A reader needs
both a subscription and a matching transition, even if the guard never
passes. Document facts intended only for display with
`<picture observations="..." reason="..."/>`.

To migrate an existing monitor, move kind checks from guards into
transition event names, keep guards on the domain fields and report
findings with `type="verify"`. In direct tests send the native event.
For integration tests, drive the original source and check the monitor's
state or its finding.

## Timing and limits

Subscriptions match exact event or state names. Use an application name
for all its actors or a configured actor name for one. SCXML guards
and event patterns still run on the delivered monitor event. An outgoing
send is a dispatch, including a scheduled send. It does not establish
delivery. Linked I/O requests and replies carry payloads. Ordinary
SCXML send spans contain the name and destination when available.
Subscribe to receipt to inspect an ordinary message's data.

Assignment traces retain the final assignment per location in a
macrostep. For simulated actors Verify also compares selected variables
after the hosts settle to catch mutations inside scripts. Intermediate
mutations within a script may cancel each other. On Live, changes depend
on the assignments present in the exported trace. A current-state read
requires a connected snapshot provider. Host crash and restart events
come from the simulated operator. An absent live trace alone cannot
establish that a remote application crashed.
