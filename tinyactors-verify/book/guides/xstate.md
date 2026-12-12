# Connect an XState application

[Book](../README.md) / Guide

Suppose your campaign is an XState machine and your team wants to keep it that way. The first integration needs a publishing entry point and a test mailbox. You can run the application with XState while TinyActors runs the monitor.

## Connect the outside ports

This sketch uses XState v5. It assumes your own `makeCampaign` accepts a gateway dependency and your adapter can observe the mailbox.

```js
import { createActor } from 'xstate'

function startCampaign(makeCampaign, gateway, mailbox, observe) {
  const stopListening = mailbox.listen(message =>
    observe('mail.arrived', { key: message.key, version: message.version }))
  const actor = createActor(makeCampaign({ gateway }))
  actor.start()
  return {
    publish: post => actor.send({ type: 'publish', post }),
    close() { actor.stop(); stopListening() }
  }
}
```

Install the listener before starting the actor. An initial action might flush pending mail. Supply publication and subscription observations from the public interfaces that acknowledged them.

A call to `send` returns before some invoked work has finished. For a virtual-clock adapter, expose pending deadlines and wait for the current work to settle. For a real-time test, wait for evidence with a bounded timeout.

## Use the structure when available

An adapter can expose active labels and taken transitions to guide exploration. For example, prefer a deployment while a delivery is waiting for a reply. The inbox monitor remains useful when the application is opaque.

If you export charts to SCXML, compare a known trace in both runtimes first. Check delayed sends, invoked services, cancellation and undefined data. JavaScript closures and custom actions need an explicit implementation in the receiving runtime. Keep the original machine as the target whenever that translation changes behavior.

[Back to the book](../README.md)
