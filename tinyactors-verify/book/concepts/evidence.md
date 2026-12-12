# When is it worth investigating?

[Book](../README.md) / Concepts

Two people can honestly tell you different things about one issue. Ann has a message saying it's fixed. Bob is looking at a page where it's still open. What would you ask them next?

I'd start with “Are we looking at the same issue?” Then “Which fix?” Then “When did you open the page?”

## Why those questions help

A title can change, so compare issue numbers. Bob might have tried two fixes, so compare commit IDs too. Someone else might have reported the problem again in the meantime. The order of events matters.

A timestamp can help, but clocks on two machines needn't agree. A request number that appears on both a question and an answer gives you a stronger connection than two timestamps that happen to be close.

## What can a reader establish?

In [chapter 9](../tutorial/09-investigate.md), the tracker has just told Ann about a fix. A second reader sees the same fix on the issue page. That gives us a good reason to trust the current page. It doesn't tell us which came first, the database write or the message to Ann.

If the page still says `new` and the issue is also on the open list, we have a contradiction in our quiet test project. Both screens use the same database. Seeing both helps us describe what a user sees. It doesn't prove which line of code caused the mistake.

If the reader can't connect, the most useful answer may be “we still don't know.”

## Can asking change the answer?

A visit signed in as Ann can consume her unseen updates. Even an anonymous read can make a later read faster by filling a cache. An investigator is another person interacting with the system.

Give that person only the tools they need, limit how long they can wait and keep their answers separate from the messages that triggered the investigation. Otherwise a monitor can end up investigating its own investigation.

For a particularly delicate question, start two copies of an experiment from [the same saved moment](../guides/recovery.md). Ask the extra question in only one. Then compare what happens on Ann's next visit.

[Back to the book](../README.md)
