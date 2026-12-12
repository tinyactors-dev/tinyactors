# 7. Wait for a fix to arrive

[Book](../README.md) / Tutorial · [Previous · Explain the extra report](06-counterexample.md)

Bob has fixed the build problem. He wants the tracker to tell Ann. Instead of opening the tracker himself, Bob includes the issue number in the message he sends with his code change.

In Git, a saved change is called a **commit**. This is a second use of the word. Until now we’ve been talking about the database committing a write. Here Bob is saving code in Git.

## Follow the news

Bob adds this line to the bottom of his commit message.

```text
Fixes-issue: tinyactors:tinyactors-napi:1
```

The long name identifies issue #1 in the project that ships the Node package. Bob's code lives in a different repository, where several packages are developed together. That's why including the project name helps.

The tracker checks GitHub for new commits every ten minutes when everything is healthy. After it learns about the change, it asks the database to mark the issue fixed. Ann gets her news the next time her agent calls a tool while signed in.

```mermaid
sequenceDiagram
    participant G as GitHub
    participant S as Tracker
    participant C as Database
    participant A as Ann
    Note over G: Bob pushes his change
    S->>G: Any new commits?
    G-->>S: Bob's message mentions issue 1
    S->>C: Save the fix
    C-->>S: Saved
    A->>S: Who am I signed in as?
    S-->>A: Ann, and your issue is fixed
```

## Try the ordinary case

Run [Save the fix](https://ta-verify.exe.xyz/lab?case=4). Look for `commit.fixed` and `notice.fixed`. The first line says the database saved the fix. The second says Ann received the news. They're different events, even when they happen very close together.

Why does the agent ask who it's signed in as? The tracker can add updates to any signed-in answer. The `whoami` tool is a simple way to give Ann a visit without changing the issue.

## Skip the wait

Tests would get tedious if you had to wait ten minutes every time. We give the application a clock we can move. In [the notice example](../examples/support/notice.verify.mjs) we first put Bob's commit in a private imitation of GitHub. Then we do this.

```js
await t.advance('10m')
await t.call('ann', 'whoami', {})
```

Advancing the clock gives the tracker time to wake up and ask GitHub for changes. Its own chart decides how to interpret the answer. If you’ve used an `after` transition in XState, imagine moving the clock far enough for that transition to run.

Here's a question to take into the next chapter. What should we think if Ann gets the news but the monitor never hears the database say “Saved”?

---

[Next · What does a missing event mean?](08-notice.md)
