# 2. Give a reader a memory

[Book](../README.md) / Tutorial · [Previous · Can we trust the number on a receipt?](01-first.md)

Suppose you want Cy to try two ways of reporting the problem. In one test Cy quotes the title of the issue. In the other Cy includes the issue number too.

Where does Cy get the title? You could type the same string into the test twice. That would work until Bob changed the title between Ann's report and Cy's visit. A person opening the link would see the new title. Our imaginary Cy should see it too.

## Draw the part we care about

```mermaid
stateDiagram-v2
    [*] --> available
    available --> opening: open
    opening --> reading: issue
    reading --> submitting: describe
    reading --> submitting: link
    submitting --> checking: counted
    checking --> finished: issue
    finished --> [*]
```

Put a finger on `available`. Ann passes Cy a link. Follow the arrow marked `open` to `opening`. Cy is waiting for the tracker to answer. Only when the answer arrives can you follow `issue` to `reading`.

The boxes tell you **what Cy is doing**. The labels on the arrows tell you **what just happened**. We still need somewhere to remember **what Cy read**.

If you use XState, you may have put a value like that in the machine's `context`. In the files for this book the chart has a *data model*, a small collection of named values. One of Cy's values is called `issue`.

## Read five lines of a chart

Open [reporter.scxml](../examples/support/reporter.scxml). SCXML stands for State Chart XML. It's a way to write a statechart in a text file. For now, look at just this part.

```xml
<state id="opening">
  <transition event="issue" target="reading">
    <assign location="issue" expr="_event.data"/>
  </transition>
</state>
```

Read it aloud. “While opening the link, when an issue arrives, save the answer and move to reading.”

The word `issue` does two jobs here. In `event="issue"` it's the name of the incoming message. In `location="issue"` it's the name of the place to store the answer. The expression `_event.data` means the contents of the message that just arrived.

## Give the chart a job

A chart that acts like a person using our application is called a **driver**. Ann and Cy each get a separate copy of the reporter chart. A running copy is often called an **actor**. They can be in different states and remember different things.

Here's how we pass Ann's link across in a Verify test. Each `await` lets the current action finish its immediate work before we ask for the next one.

```js
const filed = await t.act('ann', 'encounter', problem)
await t.act('cy', 'open', { id: filed.id })
await t.act('cy', 'describe', { minutes: 50 })
```

`t` is the object Verify gives the test to interact with the experiment. Each call to `act` names a person, an event for their chart and the data to go with it. Cy supplies the minutes. The chart gets the title from the answer it saved.

Try following the diagram again. This time take the `link` arrow. Both arrows lead to `submitting`. The difference is in the report Cy sends along the way.

---

[Next · Let the reader choose what to do](03-data.md)
