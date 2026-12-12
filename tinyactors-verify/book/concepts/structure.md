# What can we learn from the shape of a chart?

[Book](../README.md) / Concepts

If you've drawn Cy's chart on paper, you can probably tell me which two things Cy might do next while reading an issue. Just look at the arrows leaving `reading`. Verify can use that same information.

There are three different jobs for a diagram in this book.

## 1. Help a driver choose

Look at [the reporter chart](../examples/support/reporter.scxml). It mentions `describe`, `link` and `counted`. Cy can choose the first two. Only the tracker can say the report was counted. A diagram by itself can't tell us who owns each choice.

We supply a menu of choices from outside the chart. Verify looks for items on that menu that match the current state's arrows. If a parent state also handles an event, its arrows matter too. When a choice arrives, the statechart library still decides whether the conditions on an arrow allow the move.

## 2. Help a monitor listen

A monitor might need `reply.issue` only after it has seen `commit.filed`. Verify can read both names from the chart file before the test begins. That lets it arrange delivery without asking us to maintain a second list.

What happens if a reply arrives too early? The chart handles it according to the state it's in. A message with no matching transition is normally discarded. If the early arrival matters, draw an arrow for it.

## 3. Help us find a test we haven't tried

The tracker's [project chart](../../../tinyactors-support/charts/project.scxml) has one part dealing with people and another looking for new code. Both can be active at once. That's a clue. What happens if Cy reports a problem just as the tracker learns Bob fixed it?

An adapter can tell Verify which arrows have been taken. That information helps it try less familiar paths. You can also connect a service where you never see the application chart. You'll have fewer hints about what to try, but you can still ask whether Cy got the right receipt.

[Connect XState](../guides/xstate.md) or [try the tracker through MCP](../guides/mcp.md).

[Back to the book](../README.md)
