# 8. Who should still get the post?

[Book](../README.md) / Tutorial · [Previous · Give delivery a deadline](07-time.md)

So far we have treated the audience as fixed. Now leave the gateway offline for eleven minutes. A newsletter keeps gaining and losing readers while the workers wait.

## An ordinary Tuesday

| Time | What happens |
|---|---|
| 09:00 | Alice publishes to 10,000 subscribers. |
| 09:01 | 3,412 requests have receipts. |
| 09:02 | Charlie’s request times out. The gateway goes offline. |
| 09:04 | Alice corrects a typo on the website. |
| 09:06 | 17 other readers leave before their first submission. 42 join. |
| 09:10 | An operator deploys a new worker version. |
| 09:13 | The gateway recovers. |

How many people should receive *Spring tides*?

For this publication, subscribing means “send me future posts.” Unsubscribing stops any further submissions. A message already accepted by the gateway can still arrive. The email edition is frozen at publication.

That leaves **9,983** readers owed a copy. The current subscriber list has **10,025** names. Its 42 new members are waiting for the next post.

## Try three policies

Open [the full campaign](https://ta-verify.exe.xyz/lab?policy=stable). Keep the stable delivery key so Charlie’s retry doesn't distract us. Change **Audience**.

* **Everyone at publication** sends unwanted mail to 17 people who left.
* **Everyone subscribed now** sends an old post to 42 new people.
* **Original readers who stayed** honors both choices in this history.

Charlie is the one uncertain submission. The 17 withdrawals concern other readers. If Charlie himself withdraws during the timeout, the worker must stop resubmitting. We may still need to find out whether the gateway had already accepted his message. A mailbox timestamp alone cannot tell us.

## A typo, or a change in permission?

Choose **Latest edit**. Two readers can now receive different editions even when each inbox contains exactly one copy.

Imagine the edit added a section for paying subscribers. Sending the latest body to yesterday’s free audience could expose private material. The lab models an edition mismatch. To test confidentiality, give each section an access rule and check the actual delivered content against the recipient’s entitlement.

---

[Next · Ask the gateway for evidence](09-investigate.md)
