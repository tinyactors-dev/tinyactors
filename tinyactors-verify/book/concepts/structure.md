# What the charts tell the runner

[Book](../README.md) / Concepts

The same SCXML document answers different questions for different jobs. Consider the [reporter](../examples/support/reporter.scxml). Seeing `event="describe link"` on a transition tells Verify which bound choices could make progress while Cy is reading. Seeing `event="filed counted"` tells it what a receipt can look like. The document alone cannot establish which party may produce any of those events.

## Three uses of structure

**Driver choice.** Intersect the concrete external bindings with descriptors in the active states and their ancestors. A single event can activate multiple parallel regions. Deliver one event and let the interpreter select the transitions. A payload-dependent guard may reject it. Count that separately from an edge taken.

**Monitor routing.** Index the descriptors in the whole monitor document against the adapter's available observations. A monitor moving from `waiting` to `pending` can change what it consumes without altering its contract. Route once per instance, even when both a parent and a child mention the event. The interpreter handles competing transitions. A child invoked from another document owns its own reply channel.

**Application exploration.** Inspect the [project chart](../../../tinyactors-support/charts/project.scxml). Intake and synchronization can progress independently. A ten-minute poll, the classifier timeout and recovery present opportunities to schedule an external action. Which pairs of edges have never appeared in the same history? A guided run can spend more effort there. An observer at the gateway can still judge the outcome if you remove all application labels.

## Where inference stops

An expression computing a send target may depend on a value that only exists during execution. A guard can consult application policy. An exported graph can omit actions. Exact title equivalence may be a customer requirement with no corresponding declaration in any chart.

A useful structural hint is cheap to lose. Removing it might make a symptom harder to find. Removing an essential observation changes what you are entitled to conclude. Keep those dependencies visible in the [adapter capabilities](../reference/processors.md).

This also explains why generators and properties bind outside the application. There is no testing namespace to preserve through export. A driver can be exercised by hand, and a monitor can consume a recorded feed without loading the service that produced it.

[Back to the book](../README.md)
