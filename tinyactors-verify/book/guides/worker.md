# Follow one delivery actor

[Book](../README.md) / Guide · [Delivery chart](../examples/superstack/delivery.scxml)

Imagine you are responsible for Charlie’s copy alone. Alice’s campaign can give you the publication, the post, the recipient and the frozen edition. You have no reason to know how many other readers are waiting.

## Divide the work

| Actor | What it remembers | What wakes it up |
|---|---|---|
| Publication | The email edition and audience cutoff | Alice publishes |
| Campaign | Which audience pages have produced durable jobs | Another page or a free worker slot |
| Delivery | One job, its identity and whether a receipt is outstanding | A slot, a receipt, a timeout or withdrawal |
| Observer | Which copy the reader is owed and what arrived | A public fact from the audience or mailbox |

A campaign can create 10,000 durable jobs without submitting all 10,000 at once. Have a scheduler release only as many attempts as current capacity allows. A separate actor per delivery is a convenient unit of reasoning. How many are resident in memory is an implementation choice.

## Run the worker with a pencil

```mermaid
stateDiagram-v2
    [*] --> idle
    idle --> sending: dispatch
    idle --> uncertain: restore
    sending --> uncertain: timeout
    sending --> accepted: ack
    uncertain --> accepted: ack
    uncertain --> sending: retry
    uncertain --> stopped: stop or withdraw
    sending --> stopped: withdraw
```

Give the worker `dispatch` with Charlie’s job. Entering `sending` increments a diagnostic attempt number, sends the **original job** to the gateway and starts a five-second alarm. No receipt comes back. Move to `uncertain`.

Which event would you deliver next? A late `ack` ends the wait. A `retry` uses exactly the same job, including the same provider key. A `withdraw` prevents another submission. It cannot recall a message already accepted.

The worker finishes in `accepted` when the provider issues a receipt. Charlie’s [monitor](../examples/superstack/expectation.scxml) can still be waiting for an actual delivery.

## Replace the worker

For this small chart, the campaign records the job before dispatch. When recovering an uncertain attempt, it starts a fresh actor with `restore` carrying the original job and the number of previous attempts. The actor waits for permission to retry. A campaign must also persist the completed outcome and fence off any old worker that might wake up. Otherwise two copies of the worker could both believe they own the job.

The [Node check](../examples/superstack/check.mjs) exercises the alarm, retry, late acknowledgement, withdrawal and restore paths. Its restored job is supplied by the test. The [browser experiment](https://ta-verify.exe.xyz/lab?policy=rotate) separately models serializing the whole campaign and replacing its workers. Neither is a crash test of a production store.

[Compare a deployment](recovery.md)
