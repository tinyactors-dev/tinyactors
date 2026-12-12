# 13. Can Alice still postpone?

[Book](../README.md) / Tutorial · [Previous · When everyone retries at once](12-long.md)

Alice writes a financial newsletter. At 08:00 she schedules today’s members-only post for 09:00. At 08:57 she realizes she has quoted yesterday’s closing price. She needs time to check the numbers.

Her feature request sounds small.

> Let me move a scheduled post to noon.

Imagine the team is about to build this. Before writing the handler for the button, write the sentence Alice will see after pressing it.

> Postponed until 12:00. Your subscribers won’t see this post before then.

Now we have something to test. Alice might rely on that sentence when she decides whether she needs to warn her readers.

## Try to break the promise on paper

Give one person the part of Alice and another the part of Charlie. Ask Charlie to try every ordinary way he could learn what the post says.

| Time | Alice’s screen | Elsewhere |
|---|---|---|
| 08:55 | Scheduled for 09:00 | An email worker prepares the campaign. |
| 08:57 | Alice requests noon. | The worker still has a job for 09:00. |
| 08:58 | Postponed until noon | The website now shows the new time to Alice. |
| 08:59 | Alice goes back to editing. | A deployment replaces the workers. |
| 09:00 | Still scheduled for noon | The replacement worker picks up the old job. |

**What could Charlie learn at 09:00?** He might get the email. A link in yesterday’s newsletter might already show a preview. His RSS reader might download the new headline. For this exercise even the private headline is protected.

Open [Old worker sends at 09:00](https://ta-verify.exe.xyz/postpone?case=old). Before pressing **Run verification**, predict two things. When will Charlie first see the post? How many emails will he have after noon?

The model delivers the old email at 09:00. At noon the new job runs too. One mistake has broken two promises. Charlie saw private material three hours early and received two copies.

## Write the checks before the feature

Separate the promises so a fix for one cannot quietly break the others.

| Promise | A witness that breaks it |
|---|---|
| Keep the post private until the confirmed time. | One subscriber sees protected content even a millisecond early. |
| Publish when the new time arrives. | An eligible subscriber is still missing the post on a promised channel twenty minutes later. |
| Keep the earlier email guarantee. | Two distinct emails arrive for the same post and reader. |
| Use the audience at actual publication. | Someone who left during the delay receives a copy, or someone who joined in time misses it. |

Here we assume that all five channels are enabled for these test accounts. Charlie stays subscribed. The next example adds a reader who leaves and one who joins.

Try [Only a link preview leaks](https://ta-verify.exe.xyz/postpone?case=preview). The inbox contains exactly one email, right on time. A perfectly working email monitor would miss the reason Alice is upset.

## Decide when the button must say no

What if the gateway has already taken the job and offers no cancellation? Try [confirming anyway](https://ta-verify.exe.xyz/postpone?case=promise).

Alice cannot undo the send. Superstack can still protect her from relying on a promise it can't keep. Choose [refuse the edit](https://ta-verify.exe.xyz/postpone?case=refuse). Now she knows the original schedule stands and can prepare a correction.

We just added an outcome to the product before implementing the button. In the next chapter we'll make that decision executable.

---

[Next · Verify a fix before shipping](14-guard.md)
