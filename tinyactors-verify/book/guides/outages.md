# Model a dependency that stays down

[Book](../README.md) / Guides

A one-shot refusal fits the receipt bug. A provider outage lasts across attempts and affects several participants at once. Give the dependency a life of its own.

## Keep the decision outside the service

Place this chart behind the classifier port of an isolated adapter. Give it an ordinary SCXML session. Send each delegated `decide` with its request ID. The surrounding processor resolves a pending request on the matching `urn:decision` send.

```xml
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0"
       datamodel="ecmascript" initial="healthy">
  <state id="healthy">
    <transition event="outage" target="offline"/>
    <transition event="decide">
      <send type="urn:decision" event="delegate">
        <content expr="_event.data"/>
      </send>
    </transition>
  </state>
  <state id="offline">
    <transition event="recover" target="healthy"/>
    <transition event="decide">
      <send type="urn:decision" event="unavailable">
        <param name="request" expr="_event.data.request"/>
      </send>
    </transition>
  </state>
</scxml>
```

Route `delegate` to the normal stand-in and map `unavailable` to `decide.unavailable`. Publish `decide.request` before routing to either state. Resolve the request exactly once. Add `classifier.outage` and `classifier.recover` to this adapter's `world` method and translate them to `outage` and `recover`. These two environment inputs are specific to this extension.

```js
await t.world('classifier.outage', {})
await t.act('cy', 'describe', { minutes: 50 })
await t.advance(t.draw('interruption', around('5s')))
await t.world('classifier.recover', {})
```

Here unavailability is immediate. Varying the duration will only change behavior if additional work occurs in that interval. Schedule another reader, or hold a response to explore the five-second timeout. An explicit unavailable answer and silence exercise different transitions.

## Check the world as well

Place two requests inside the outage and one after recovery. Verify the first two see unavailability and the third reaches the stand-in. Include an exact-ID control that should bypass the classifier. If the world is checkpointable, restore halfway through and repeat the second request. An always-healthy provider after restore means the adapter lost part of the world. Include the chart, pending requests and response deadlines in its saved image.

[Back to the book](../README.md)
