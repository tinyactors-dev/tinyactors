# 12. Keep the desk open

[Book](../README.md) / Tutorial · [Previous · Test an explanation](11-repair.md)

So far you’ve been able to press Run and start with an empty tracker. That makes a bug easy to repeat. Some questions only become interesting when a person comes back to the same installation.

Open the [live support desk](https://ta-verify.exe.xyz/live). Find the number of saved reports. Take a minute to read the next paragraph, then look at the number again.

The desk runs on the server. Ann's agent visits the same issue every few seconds, reads its current count and sends a report. On every other visit, the lab refuses one or two attempts to save it. Ann's agent retries. A monitor follows the successful writes across **all** of these visits.

Did the number change while you were reading? It keeps changing when you close the page too.

## Take your time with one visit

Press **Pause view** or choose an earlier visit. You're holding a copy of what the desk saw. The test carries on in the background.

1. Find the first answer from the issue page. Write down the count.
2. Count the saved reports during this visit. Leave out any refused attempts.
3. Add those two numbers. Compare the result with the receipt and the final issue page.

The monitor has been doing the same arithmetic since the first filing. A visit marked **Mismatch** means at least one comparison failed. After a mismatch the desk rebuilds the tracker from the saved reports. The monitor keeps its own count. Choose the following ordinary visit to see whether the mistake carried over.

Press **Resume live** when you're ready. The page keeps the twenty most recent visits and the latest mismatch. If the worker itself restarts, it recovers the saved reports from the database. A visit interrupted in the middle stays marked as interrupted.

## What if a day passes between visits?

The live desk uses real pauses between actions. Its simulated application clock stays still. To explore a calendar instead, we can make one visit per simulated day. In Verify, each trip through a test function is called an **episode**. Several episodes can share one installation.

Here’s the daily routine. `problem` is the same twenty-minute report each day.

```js
const result = await t.call('ann', 'report_issue', problem)
await t.call('public', 'get_issue', { id: result.id })
await t.advance('1d')
```

After a week starting from an empty desk, we'd expect seven reports and 140 minutes. After two weeks, fourteen and 280. The [guide to longer runs](../guides/soak.md) has the full exercise, including how to stop at the end of a week and pick up again.

## Take one idea back to your application

Think about the last time you pressed a button twice because you weren't sure the first press worked. What could you check afterward? A booking might show up twice. An invitation might be missing. An invoice might have the wrong total.

Start with one person, one action and one answer you can check for yourself. Give a chart the job of remembering what you just did. Once that works, let the world interrupt you.

---

[Choose a guide](../README.md)
