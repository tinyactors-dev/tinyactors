# 9. Ask a second reader to check

[Book](../README.md) / Tutorial · [Previous · What does a missing event mean?](08-notice.md)

If a friend said “My issue says fixed, but I’m not sure,” what would you do? I'd open the link. If the issue still looked new, I'd check whether it was on the list of open issues too.

We already know how to write a chart that opens a link. Let's give a small chart that job whenever the monitor needs help. We’ll call it an **investigator**.

## Watch the investigator work

Run [Refuse the fix write](https://ta-verify.exe.xyz/lab?case=5) again. This time start at `suspect` and read down. The lines that begin with `probe` are questions and answers from our extra reader.

| Event | What the reader learns |
|---|---|
| `probe.get_issue` | The reader asks for Ann's issue. |
| `probe.issue` | The issue still says `new`. |
| `probe.known_issues` | The reader asks for the open issues in that project. |
| `probe.list` | Ann's issue is on the list. |

The reader can do this anonymously. That's a small but important choice. A visit using Ann's account might mark her updates as read and change what she sees next.

## How one chart asks another for help

In SCXML, `invoke` starts a child actor when the parent enters a state. Here's the line in [the monitor](../examples/support/monitor.scxml) that starts [the reader](../examples/support/investigator.scxml).

```xml
<invoke id="probe" type="scxml" src="investigator.scxml" namelist="id"/>
```

The parent gives the child a name, `probe`, and sends along the issue ID. The child opens the issue and decides whether it needs the list. When it finishes, the parent gets an event called `done.invoke.probe` carrying the answers. If you've used `invoke` and `onDone` in XState, this is the same basic conversation.

The parent also sets a five-second timer. Leaving the state cancels the timer and stops the child if it’s still working.

## Try to change the monitor's mind

| Run this case | Why the monitor reaches its answer |
|---|---|
| [Save the fix](https://ta-verify.exe.xyz/lab?case=4) | The saved change matches the notice. No extra reader is needed. |
| [Refuse the write](https://ta-verify.exe.xyz/lab?case=5) | Both screens still show an open problem. The monitor confirms a contradiction. |
| [Hide the write](https://ta-verify.exe.xyz/lab?case=6) | The reader finds the very fix Ann heard about. This supports her notice. |
| [Silence the reader](https://ta-verify.exe.xyz/lab?case=7) | Five seconds pass without an answer. The monitor says it can't decide. |

In the third case the lab uses the word **corroborated**. It means another observation supports what Ann saw. It tells us the issue is fixed now. It can't tell us exactly when it was saved.

Our desk was quiet while the reader checked. In a busy project someone might have reopened the issue in between. Before using this monitor there, we'd need to account for that possibility.

---

[Next · Find out why a workaround disappeared](10-replay.md)
