---
name: landing-page-exhibits
description: Plan, build, and review examples, simulations, diagrams, and animations on the tinyactors.dev homepage and other pitch pages. Use when choosing what a landing-page exhibit should prove, changing its interaction or visual design, or checking it as a first-time visitor on desktop and mobile.
---

# Landing-page exhibits

Read the website's [pitch guidance](../../../AGENTS.md#the-pitch), the
[copywriting skill](../copywriting/SKILL.md) for copy changes, and the
[Tiny Actors design skill](../../../../.agents/skills/tinyactors-design/SKILL.md)
for visual work. Use this skill to connect the page's promise to what the
reader sees and can do.

## Choose a situation the reader recognizes

- Write down the decision or behavior the exhibit should make visible.
  Start with a task someone already does, such as reconnecting a browser,
  and give the reader enough context to understand the first action.
- Introduce the participants and their connections as they become relevant.
  Give the reader an observable consequence before introducing a term like
  statechart or property testing. Keep one scenario across adjacent sections
  when it can explain their different claims.
- If the example depends on knowledge only the maintainer has, ask one
  question at a time. Ask for the sequence that exposed the issue, what
  proved the cause, or what justified the rollout. Keep that evidence in
  the interview records and use it to shape the public explanation. The
  [billing cutover interview](../../../../interviews/2026-11-29-billing-cutover.xml)
  shows how live comparison and replay built confidence in a change.
- Put a measurement beside the claim it supports and link to its method.
  Name the workload, runtime, and population when they affect the result.
  The homepage's WebSocket benchmark measures started chart instances.
  Live sockets, requests, and Redis subscriptions have their own costs.

## Build the exhibit around the behavior

- When the exhibit teaches simulation or inspection, run the chart that owns
  the behavior and derive the visible state and messages from its execution.
  Use a controlled clock and stateful stand-ins for external services. Where
  a queue or database explains an outcome, show what it currently holds.
- Give simulators ordinary controls that can lead to different outcomes.
  Start with the system before anything goes wrong. Let the reader discover
  the outcome through normal actions and show a property violation when the
  assertion fails. A guided replay is useful when the goal is to explain one
  sequence, such as a deployment.
- Teach property testing in three steps. Run one case, generate many and
  check the same rule, then shrink a failure. State precisely when the
  rule applies. For example, each disconnect starts a new retry window.
- Use the design system's Instrument plate and schematic primitives when
  they fit. Make motion show a connection, state change, or change of scale.
  Put controls next to the result they affect and preserve the explanation
  for readers who use reduced motion.

## Review it in reading order

1. Open the built page from the top as someone who has never heard of Tiny
   Actors. Say what each thing is, what it does, and why it matters using
   only what has appeared on screen so far.
2. Run the normal path and an alternate path where the exhibit supports one.
   Check that the diagram, labels, and result agree. Confirm that replay
   starts from the same state and that controls work by touch and keyboard.
3. For a substantially changed exhibit, record a phone-sized walkthrough and
   watch it in order. Check that the current state and its controls can be
   seen together, labels are readable, and floating UI does not cover them.
   Check a narrow phone, desktop, light and dark themes, and reduced motion.
4. Report concrete findings with sections or timestamps. Recheck the
   affected sequence after fixes. Use the existing website tests for build,
   link, and example checks.

The [homepage exhibits](../../../demos/homepage-motion/main.mjs) are working
references. The reconnect example introduces the WebSocket before the
capacity, property-testing, and deployment exhibits reuse it.
