# Give a dependency an outage

[Book](../README.md) / Guides

In [chapter 4](../tutorial/04-world.md) we refused one write. A real outage can last long enough for several people to notice. If the classifier is offline when Ann asks for help, it might still be offline when Cy tries.

You could put a fault rule on each call. But can you predict how many calls people will make? A little statechart makes the experiment easier to describe.

## Give the classifier two states

Follow the `decide` arrow in each state. When healthy, the chart forwards the question to the usual classifier. While offline, it immediately tells the caller that help is unavailable.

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

The `request` field tells the surrounding processor which waiting caller should receive the answer. That matters when several questions arrive close together.

## Connect the chart

This is an extension to the [support adapter](../reference/support.md). Start the chart alongside the classifier. Route each question to it as `decide` and publish `decide.request` for the monitor. The processor named `urn:decision` has two jobs. For `delegate` it calls the normal service. For `unavailable` it replies with `decide.unavailable`. Answer each request once.

Give your adapter's `world` method two new events. Translate `classifier.outage` to `outage` and `classifier.recover` to `recover`. Now you can tell a short story.

```js
await t.world('classifier.outage', {})
await t.act('cy', 'describe', { minutes: 50 })
await t.advance(t.draw('interruption', around('5s')))
await t.world('classifier.recover', {})
```

Here the classifier answers immediately to say it's down. Making the outage last longer only matters if another question arrives during it. Try a second reporter before recovery, then a third afterward. Verify that the first two requests saw the outage and the third reached the normal service.

What if the classifier never replies at all? That calls for a different experiment. Use the `silent` action and see what the application does when its own timer expires. [The processor reference](../reference/processors.md) lists the choices.

[Back to the book](../README.md)
