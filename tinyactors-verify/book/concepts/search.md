# What a passing run establishes

[Book](../README.md) / Concept

Imagine we try every combination of two kinds of loss and two choices after a timeout. We have four histories. We can say something precise about those four. Add a deployment, a new key format and several recovery times, and the set changes.

## Three ways to explore

**Sampling** draws choices from the supplied domains. It can give common stories most of the time and occasionally try a rare interaction. The fraction of failing tests estimates customer impact only if the inputs and dependencies actually resemble customer behavior.

**Guided search** prefers choices that reach unfamiliar situations. It is useful when failing over during an outstanding send is difficult to arrange. Its bias is intentional. Its failure frequency is a poor forecast of production frequency.

**Enumeration** visits every exposed alternative within stated bounds. It cannot explore a failure mode absent from the model, such as a provider independently delivering the same accepted message twice.

## A stronger argument

The [two-history argument](../tutorial/06-counterexample.md) goes beyond a list of failed trials. Under the stated assumptions the sender has identical evidence in the two histories. A decision based on that evidence cannot distinguish them. That argument applies to any local policy limited to those observations.

Keep the assumptions next to the result. A provider with durable deduplication changes the problem. A real deployment with an undocumented key lifetime introduces a new one.

[Back to the book](../README.md)
