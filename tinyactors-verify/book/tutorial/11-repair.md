# 11. How long does a delivery key last?

[Book](../README.md) / Tutorial · [Previous · Restart in the middle of a campaign](10-replay.md)

Let's give the gateway a memory. When it accepts a request, it saves the delivery key and the result together. Another request with the same key and payload gets the saved result. Only the first acceptance creates mail.

People often call this an **idempotency key**. One useful way to think about it is to ask what should stay the same when you press Send again.

| Part of the request | Keep it on retry? |
|---|---|
| Publication, post and subscriber identity | Yes |
| Edition and destination chosen for that delivery | Yes, subject to consent and address safety |
| Attempt number used for diagnostics | No |
| Worker process identifier | No |

The gateway must also handle simultaneous submissions atomically. Two workers that both check an empty table before either saves a row could both send.

## Find the boundary

Choose [Forget keys after 10 minutes](https://ta-verify.exe.xyz/lab?policy=expire&recover=11). In history A the provider first accepted the request at 09:02.

| Retry | Age of key | Result in A |
|---|---|---|
| 09:11 | 9 minutes | Recognized |
| 09:12 | 10 minutes | Expired. Another copy arrives. |
| 09:13 | 11 minutes | Expired. Another copy arrives. |

History B has no earlier acceptance to remember. Its retry works each time.

A promise of “ten minutes” has a boundary. We chose to forget the key at equality. Check the provider’s contract before choosing this rule in your own tests.

## What can we promise Alice?

In this model, if a first or retried submission reaches the gateway in time, each acceptance produces exactly one inbox insertion. If every retry uses the same payload and key while the gateway still remembers the first acceptance, there is at most one such insertion.

Real providers can bounce a message, suppress it, forward it or deliver it late. A provider that deduplicates submissions gives us a useful guarantee at one boundary. Evidence about Charlie’s actual inbox requires another.

The interesting design decision comes when the safe retry window ends. Would Alice prefer a review queue of uncertain deliveries, a risk of duplicates, or a risk of omissions? Make that decision visible to her.

---

[Next · When everyone retries at once](12-long.md)
