# Test both sides of a deadline

[Book](../README.md) / Guide

Three timers influence Charlie's mail. The worker gives up waiting for a receipt. The provider eventually forgets an accepted key. Alice has promised a delivery deadline. Give each timer an owner and a starting event.

| Timer | Starts at | Reset on worker restart? |
|---|---|---|
| Attempt timeout | Submission | Restore the remaining time or explicitly start a recovery attempt |
| Key retention | First acceptance | No |
| Delivery deadline | Publication | No |

## Probe the boundary

The provider remembers a key while its age is less than ten minutes. Arrange an acceptance and lose its reply. Starting at acceptance, generate three retry ages.

```js
const age = t.draw('retry age', around('10m'))
await t.advance(age)
```

That yields 599,999, 600,000 and 600,001 milliseconds. Hold retry dispatch until the chosen time, then release it once. If the worker already retried at minute three, the value you selected has very little to do with the observed result.

## Resolve a tie

A gateway can expire a key before processing a request stamped at the same instant. A mailbox audit can do the opposite and include arrivals stamped at its cutoff. State those rules independently.

When the platform gives no ordering guarantee, schedule both orders. Preserve the order chosen in the journal. A trace containing only wall-clock strings rounded to seconds may be too coarse to explain a failure.

The [interactive experiment](https://ta-verify.exe.xyz/lab?policy=expire&recover=12) uses whole minutes and the same strict retention rule.

[Back to the book](../README.md)
