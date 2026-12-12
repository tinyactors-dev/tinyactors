# 4. What if the database says no?

[Book](../README.md) / Tutorial · [Previous · Let the reader choose what to do](03-data.md)

It's easy to imagine a test that says “Click Try again.” Getting the button to appear is the interesting part. Something has to go wrong first.

Return to the lab and choose [Refuse a write, then retry](https://ta-verify.exe.xyz/lab?case=1). Run the experiment. Find `fault.refuse.counted` and read one line above it and one line below it.

Cy asked to add a report. The database didn't save it. The tracker told Cy the request had failed. So far, the tracker has told the truth.

## Where did we put the fault?

The tracker asks another piece of software to save each report. A chart can make this request by sending a message to an **I/O processor**. You can think of the processor as the part that knows how to do the actual work, such as writing a row to a database.

In our private installation we put a small rule at that boundary. On one particular request, the rule returns an error before the database gets a chance to write anything.

```mermaid
sequenceDiagram
    participant C as Cy
    participant S as Tracker
    participant P as Processor
    participant D as Database
    C->>S: Add my report
    S->>P: Save it
    P-->>S: Could not save
    S-->>C: Failed
    C->>S: Try again
    S->>P: Save it
    P->>D: Write the report
    D-->>P: Saved
    P-->>S: Saved
    S-->>C: Receipt
```

The application, people, clock and services involved in one experiment form its **world**. We can change the world around a chart and let the chart decide how to respond.

## How to pick the right write

The tracker calls its database the `catalog` and its list of saved changes the `ledger`. Adding an entry is called `ledger.append`. An entry of kind `counted` means someone has reported an existing issue.

```js
t.intercept({
  port: 'catalog',
  event: 'ledger.append',
  when: data => data.kind === 'counted'
}, 'refuse')
```

Read the rule from the inside out. Look for a repeat report, on its way into the history, at the database processor. Refuse it once. That last detail gives Cy a chance to succeed on the second attempt. Ann's original filing has a different kind, `filed`, so the rule leaves it alone.

In [the full example](../examples/support/count.verify.mjs), `oneOf('pass', 'refuse')` also gives us a visit where everything works. That ordinary visit helps us tell what difference the interruption made.

## Make a prediction

Cy's chart saves the original report while waiting. When the error arrives it can send the same report again. Imagine you're keeping count with a pencil. How many marks should you make for those two attempts?

Keep your answer handy. We're about to teach a statechart to do the same job.

---

[Next · Teach a chart to keep count](05-monitor.md)
