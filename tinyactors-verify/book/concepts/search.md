# What does a passing run establish?

[Book](../README.md) / Concepts

Imagine I tell Bob, “It passed.” His first question is likely to be “What did you try?”

For the workaround story we have an unusually clear answer. We tried both of Bob's edits, both ways of sending the report, three ways of recovering the tracker and two settings for the classifier.

```text
2 × 2 × 3 × 2 = 24 stories
```

If we try all 24 and see the right issue and advice every time, we've learned something useful. We can say exactly which choices worked together. We haven't tried two maintainers changing the same title at once. We also haven't learned how frequently any of these situations happen to customers.

## How to choose stories

**Sampling** is like drawing a card from a pack, putting it back and drawing again. Some stories will come up more than once. Others might never appear.

**Guided search** gives extra attention to things the test has rarely seen, like a timeout or an arrow nobody has followed yet. It's useful for finding surprises. It changes how often each story comes up.

**Enumeration** tries every choice in a finite test. If we stop after ten of the 24 stories, there are still fourteen left to explore. Verify calls the choices still waiting to be explored the *frontier*.

Even a complete enumeration relies on the choices we made available. A clock, network or scheduler we didn't control can introduce possibilities outside that list.

## Why visiting every state isn't enough

Two copies of the tracker can both be waiting for a report. In one, a title change reached the lookup table. In the other, the table still has yesterday's title. The same next report produces different answers.

So keep track of which arrows the test has tried, but also ask which people, saved data and outside conditions were present when it tried them. [The coverage guide](../guides/coverage.md) shows how to check that the important comparison actually happened.

A helpful result for Bob might read “We tried all 24 combinations on the updated tracker. Every receipt referred to the original issue and included the workaround. We allowed one edit at a time.”

[Back to the book](../README.md)
