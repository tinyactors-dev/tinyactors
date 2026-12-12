# Superstack contract

[Book](../README.md) / Reference · [Lab source](../examples/superstack/README.md)

Superstack is the fictional service used throughout the book. Two related examples use the same delivery rules. The interactive model compares whole campaigns. The Verify scenario describes one ambiguous delivery using the proposed adapter.

## Product rules

* Each publication has an owner. The owner publishes an immutable email edition of a post. Editing the website changes its displayed revision. Sending a correction would require a separate explicit publication decision.
* Capture the eligible audience at publication. A later subscription applies to future posts. A withdrawal stops further submissions. An already accepted message may still arrive.
* A key identifies one publication, post and subscriber. A new attempt, a typo edit and a new worker version all preserve that identity. One immutable destination per reader is assumed in the model.
* A complete mailbox feed must show one copy for each outstanding obligation by 09:20, no second copy through the observation interval, and no copy for ineligible readers. An absent observer makes the affected conclusion inconclusive.
* The gateway in the model inserts one message per new acceptance immediately, with no independent downstream loss or duplication. It recognizes a remembered token atomically. Keeping a token while changing the body is an invalid client policy in a real integration. For the lab's edition experiment, a remembered token returns the original receipt and ignores the changed body.

## Interactive model

The [postponement exercise](../tutorial/13-postpone.md) adds a scheduled state before publication. Preparation creates provisional work. A confirmed time change moves the audience cutoff and the delivery deadline. Membership at actual publication determines eligibility. Withdrawing before any submission still stops pending mail. The [test account reference](accounts.md) describes the separate HTTP implementation and its shorter test clock.

[`campaign(options)`](../examples/superstack/mail.mjs) starts a fresh world. The browser calls it once for each loss mode. Times are integer minutes after 09:00. The 09:20 audit includes arrivals at minute 20.

| Option | Values and default |
|---|---|
| `size` | `10000` by default, or `3` |
| `lost` | `reply` by default, or `request`. Only the first submission for Charlie is affected |
| `policy` | `retry` by default. `stop` abandons uncertain work. `stable` retains keys for 1,440 minutes. `rotate` uses the same retention but changes worker keys on deploy. `expire` retains keys for ten minutes |
| `audience` | `snapshot` by default honors the original membership and withdrawals. `current` adds late joiners. `frozen` ignores withdrawals |
| `redeploy` | `true` by default. Serialize and reconstruct jobs at minute 10 |
| `edit` | `false` by default. When true, use the latest revision on subsequent sends |
| `recover` | Integer 11 through 20. Default 13. Browser controls expose 11, 12 and 13 |

Key age starts at first acceptance. A retry at exactly the retention limit counts as new. The `retry` and `stop` providers have no deduplication. Job identity and provider tokens are distinct, which lets the observer recognize a duplicate despite a token change.

| Cohort | Full campaign | Small campaign |
|---|---:|---:|
| Initial subscribers | 10,000 | 3 |
| First batch acknowledged | 3,412 | 1 |
| Charlie's subscriber number | 3,413 | 2 |
| Withdraw before first submission | 17 | 1 |
| Join afterward | 42 | 1 |
| Eligible copies | 9,983 | 2 |

The lab serializes the jobs in memory. It does not crash a process or send traffic to an external provider. All remaining sends fit into the recovery minute. Real queue capacity is a separate [load exercise](../guides/load.md).

## Verify adapter

`superstack({ audience: ['charlie'], policy: 'retry' })` supplies Alice's publication `field-notes` and one subscriber. With no interception the first send succeeds. Under `silent` or `loseReply` the first call times out, the worker parks uncertain work until minute 13 and the original deadline fires at minute 20. In this one-reader fixture the first attempt is scheduled at minute 2.

| Boundary | Operations |
|---|---|
| `urn:superstack` | `publish({publication,title})` returns `published({post})` or `rejected`. `edit({post,text})` returns `edited` or `rejected` |
| Client | `readPost({post})` reads a visible post. The agent exercise adds intent and draft identifiers |
| Processor | `gateway` / `submit` receives `{key, subscriber, version, token}`. `silent` skips the call. `loseReply` suppresses its successful response |
| `urn:lookup` | Optional read-only `lookup({key})` returns `accepted` or `unknown`. The investigator can also time out |
| Recovery | `restart` restores pending jobs. `rebuild` derives them from durable campaign records. Neither rolls back external mail |

## Observations

Every delivery observation carries `key`. The adapter routes events to the relevant monitor. In the local chart harness the harness itself supplies only Charlie’s records to his instance.

| Name | Meaning |
|---|---|
| `expected` | The independent audience observer created a promise with `version` |
| `cancelled` | A withdrawal cancelled a still unsubmitted obligation |
| `send.timeout` | A worker's waiting period ended without a reply |
| `mail.arrived` | A distinct insertion in a test inbox with `version` |
| `deadline` | All observable events through the cutoff have been processed for this promise |

The [monitor](../examples/superstack/expectation.scxml) emits `checked` on the first on-time arrival. `duplicate`, `missing`, `late`, `changed`, `unwanted` and `unexpected` are failures. The JavaScript audit groups all ineligible recipients under `unwanted` and returns affected subscriber IDs per category. Categories can overlap. A delivery after a previously unknown acceptance during withdrawal needs a richer policy than the pre-submission cancellation in this fixture.

[Back to the tutorial](../tutorial/01-first.md)
