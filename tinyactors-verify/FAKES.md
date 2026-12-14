# Writing a fake service

A processor in a world receives the same event as the real service. Send a domain event back to the caller. For instance, a payment service can count charges and generate a receipt.

```xml
<transition event="charge">
  <assign location="charges" expr="charges + 1"/>
  <send targetexpr="_event.origin" event="charged">
    <content expr="({ charge: 'ch' + charges })"/>
  </send>
</transition>
```

Use `eventexpr` for a computed name. A payload can come from `content expr`, `param` or `namelist`. An empty linked reply carries an empty object. A declined card is a business response such as `declined`. Use `<send type="verify:fail"/>` for a transport failure that should return `error.communication`. Use `<send type="verify:ack"/>` to finish a notification without sending an event to the caller.

## Delays and overlapping requests

For a fixed delay, put `delay="2s"` on the reply. Its payload is evaluated immediately. To make the decision later, keep the original event with the work. For example, each delayed message below carries its own request.

```xml
<transition event="charge">
  <send event="ready" delayexpr="_event.data.delay">
    <content expr="_event"/>
  </send>
</transition>
<transition event="ready">
  <send targetexpr="_event.data.origin" event="charged">
    <param name="charge" expr="_event.data.data.charge"/>
  </send>
</transition>
```

A spawned actor can receive `incoming: _event` as a parameter and answer `incoming.origin`. A queue can hold whole events and return each answer to the corresponding event's origin. A single shared variable works only if the chart accepts one outstanding request. See the [exchange](worlds/obsidian/exchange.scxml), [scanner](worlds/attachments/scan.scxml) and [installation](worlds/obsidian/installation.scxml).

To report progress before the final reply, keep using that same request.

```xml
<send type="verify:progress" targetexpr="incoming.origin" event="image.progress">
  <content expr="({ sent: sent, total: file.size })"/>
</send>
```

## Delivery

Verify compiles ordinary sends to `_event.origin` or a saved event's dotted path ending in `.origin` in the surrounding world charts. Application charts remain unchanged. A direct caller receives the ordinary event. For linked requests the link adds `via.link` to an object payload. Reserve that field for Verify. If the linked request uses an array or primitive, use `type="verify:reply"` explicitly. All four `verify:` send types default to the current request's origin.

The link matches each reply to the forwarded send, then returns the event under the application's original send ID. A dropped request never reaches the fake. A lost answer allows the fake to act but suppresses its reply and progress. A late answer delays only the final reply. A duplicate delivers two requests and suppresses the copy's reply. A held answer waits for the next answer or the hold timeout.

The source chart stays readable in Verify. The compiled link protocol is internal. [Link tests](test/link.test.mjs) exercise faults and two overlapping requests answered in reverse order.
