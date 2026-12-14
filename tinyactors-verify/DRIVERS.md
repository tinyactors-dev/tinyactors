# Choosing a driver action

A driver accepts ordinary SCXML events. Put a chooser invocation in
a state where the driver should decide what to do next.

```xml
<state id="deciding">
  <transition event="rest" target="waiting"/>
  <transition event="note.write" target="waiting">
    <send targetexpr="vault" event="save">
      <content expr="_event.data"/>
    </send>
  </transition>
  <invoke type="verify:chooser" src="episode" id="edit">
    <param name="question" expr="device + ' edit'"/>
    <param name="options" expr="[
      {value:'rest'},
      {value:{event:'note.write',data:generateNote()}, weight:3}
    ]"/>
  </invoke>
</state>
```

Here the driver's own script implements `generateNote()`. Keep its
inputs deterministic. A waiting state can use a delayed event to enter
`deciding` again. The first option is the simplest for shrinking.
A string value names an event with an empty object payload.
The invoked service delivers the selected event with its data directly
to the invoking actor. An invocation makes one decision. A targetless
transition does not start another decision. Leaving the state withdraws
an unanswered question, even when re-entering with the same invoke ID.

## Discover actions from transitions

For simple decisions you can omit the parameters.

```xml
<invoke type="verify:chooser" src="episode" id="pick"/>
```

The service reads the active configuration, including parent states.
It offers named events with valid top-level examples from the
[action schemas](ui/README.md), or an empty object when valid and no
examples were supplied. Mark private events such as timers with
`x-internal`. Each example is an option. SCXML evaluates guards on
delivery. Supply explicit options for state-dependent values, guards,
weighted decisions or parallel regions that should decide independently.
Use a stable question name for replay. The default uses the actor and
invoke ID. The SCXML compiler requires a source, hence `src="episode"`.

## Manual control and replay

In Simulation, use the driver's action menu to send a domain event
directly. Choose **Choose at next turn** to pause at its next decision.
Answer one offered option or return control to sampling. Fuzzing and
replay use the same event transitions and the episode's single seeded
chooser. A journal entry records the question, options and selected
value. Keep the event names and payload shapes stable for replay.
The scheduler, links and processors may still exchange internal
`choose` and `chosen` messages with the shared chooser.

The [shopper](test/worlds/shop/world/shopper.scxml) uses both styles.
The [writer](worlds/obsidian/writer.scxml) generates its own options.

When a state exits while its decision is held, the chooser records a
null answer. Replay waits for the same exit and delivers no event for
that decision. Later answers stay aligned with the questions that
produced them.
