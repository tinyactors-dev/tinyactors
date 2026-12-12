# Ask for more evidence

[Book](../README.md) / Guides

Start with the situation in [chapter 9](../tutorial/09-investigate.md). Ann heard about a fix. We missed the database event. An extra reader can check the public issue.

Before writing the reader, make a list of things that would change your mind.

| If the reader sees… | We can say… |
|---|---|
| The same issue fixed by the announced change | The page now supports the notice. |
| A new issue that still appears on the open list | The two screens disagree with the notice, assuming nobody edited the issue in between. |
| A fix with a different commit ID | We need to know what happened between the two fixes. |
| A different issue, a refusal or no reply | We still need evidence about Ann's issue. |

The third row is worth keeping. “Fixed” can be true while the claim about **this** fix is still uncertain.

## Decide who asks and who judges

Give [the reader](../examples/support/investigator.scxml) an issue number and permission to use two read-only tools. It returns what it found in `donedata`, the information a child sends back when it finishes.

Let [the parent](../examples/support/monitor.scxml) remember the expected commit ID. It starts the reader on entering `investigating`. Another copy of the same notice while it waits won't start another reader. If copies can arrive after the investigation ends, filter repeated deliveries before opening another investigation.

## Make the second question fail

In a copy of [the notice test](../examples/support/notice.verify.mjs), choose `'refused'` and add this rule before Bob pushes the fix.

```js
t.intercept({ port: 'probe', event: 'known_issues' }, 'silent')
```

The issue page answers, but the list stays silent. After five seconds the result should be inconclusive. The evidence table asked for both answers. One isn't enough.

Try making the first tool, `get_issue`, stay silent instead. There should be no request for the list. Finally, try `limits: { probes: 1 }` without a silence rule. The test has only enough resources to ask one question. Running out of resources can't establish that the service broke its promise.

[Back to the book](../README.md)
