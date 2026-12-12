# 2. Let Alice publish a post

[Book](../README.md) / Tutorial · [Previous · One timeout, two inboxes](01-first.md)

Alice can own several **publications**. A publication has its own subscribers and a collection of **posts**. Publishing a post starts a **campaign**, the work of sending that post to its readers.

Alice can see her published post while thousands of individual deliveries are still waiting. So we give Alice and the delivery workers separate memories.

## Draw Alice’s morning

```mermaid
stateDiagram-v2
    [*] --> writing
    writing --> submitting: publish
    submitting --> writing: rejected
    submitting --> reading: published
    reading --> editing: correct
    editing --> reading: edited
    editing --> reading: rejected
```

Start with your finger on `writing`. The event `publish` moves you to `submitting`. Alice has clicked a button. Has she got a post she can edit yet?

Wait for `published`. Superstack gives her the new post’s identifier. Move to `reading` and write the identifier on a scrap of paper. When Alice spots a typo, use the number on the paper to edit the right post.

An **actor** is one running instance of a chart with its own state and data. Bob can run the same chart for his publication. He gets his own scrap of paper.

## Read one transition

The [author chart](../examples/superstack/author.scxml) uses SCXML, an XML format for statecharts. These three lines do the part where you picked up the pencil.

```xml
<transition event="published" target="reading">
  <assign location="post" expr="_event.data.post"/>
</transition>
```

`event` names the message. `target` tells us where the finger moves. `assign` copies a value from the reply into Alice’s memory. In XState you might recognize the same pattern as an action that assigns a field of context.

When a chart plays a participant in a test, we call it a **driver**. Alice’s driver sends ordinary requests and waits for ordinary replies. You can read its entire source without finding a random number or an assertion.

## Try an unexpected order

Give Alice `publish` twice before the reply arrives. This chart ignores the second event while submitting. That's a statement about our model of Alice. A second browser tab could still submit the same draft. To explore that possibility give her two sessions and the same draft identifier.

You've just used the shape of a chart to find something your test cannot yet do.

---

[Next · Choose a reader who belongs here](03-data.md)
