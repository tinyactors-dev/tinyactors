# Investigate an uncertain delivery

[Book](../README.md) / Guide

Use a second chart when one more observation might settle a question. A gateway inquiry is useful only if it names the original submission and leaves the mail queue unchanged.

## Give the child a bounded task

This [investigator](../examples/superstack/investigator.scxml) receives a key from its parent. It asks a read-only provider port for the result and waits up to five seconds. The parent can store the child's answer as it returns.

```xml
<transition event="done.invoke.lookup" target="review">
  <assign location="evidence" expr="_event.data"/>
</transition>
```

Declare `evidence` in the parent's data model. Give the invocation the ID `lookup`. The child has its own session, so a delayed answer to an earlier lookup cannot settle a new inquiry.

## Decide what each result licenses

* **Accepted.** Save the provider's message identifier. Keep waiting for an inbox observation.
* **Unknown.** Check whether the lookup includes in-flight work and whether its index is current. Absence in a lagging index cannot authorize a retry.
* **Timeout.** Report an inconclusive investigation. Keep any independent proof of a duplicate.

For a useful negative control, hide the observer’s first acceptance while allowing the submission to succeed. The investigator should rediscover that acceptance. Repeat with the inquiry unavailable. If both runs produce the same confident failure, the monitor has confused missing evidence with a missing message.

The browser model exposes both histories to the reader. A worker gains this lookup only if its actual provider contract offers it.

[Back to the book](../README.md)
