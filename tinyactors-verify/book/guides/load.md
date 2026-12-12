# Try overlapping requests

[Book](../README.md) / Guides

Ann has pressed Send. The database has saved her report but its reply is slow. What if Cy submits another report while Ann is still waiting?

To make this easy to repeat, we can delay the reply by three seconds and give Cy a turn after one second.

## Set up two people and a clock

Use the version of the [count monitor](monitors.md) that checks the final issue page. Let Ann make the first report. Save the arguments as `problem` and the issue number as `id`. Then run this part of the test.

```js
t.intercept({
  port: 'catalog', event: 'ledger.append', when: d => d.kind === 'counted'
}, { delay: '3s' })

await t.parallel({
  ann: a => a.call('ann', 'report_issue', { ...problem, id }),
  cy: async b => {
    await b.advance('1s')
    return b.call('cy', 'report_issue', { ...problem, id })
  },
  clock: async c => {
    await c.advance('4s')
  }
})
await t.call('public', 'get_issue', { id })
```

The first line of work inside `parallel` starts Ann's second request. The next gives Cy a wake-up time. The last makes sure time keeps moving even while both people are waiting. All three use the same clock.

Look for Cy's request between Ann's request and her receipt. It's worth checking the order. Some applications put incoming messages in a queue and finish one before starting the next. Two people can be waiting at the same time even when the server handles their reports one by one.

If all three reports cost twenty minutes each and all succeed, expect three reports and sixty minutes on the final page. For this exercise you can leave the accuracy of the individual receipts to the simpler test.

## Add more people slowly

Keep the number of requests fixed. First have everyone write to the same issue. Then spread the same requests across several issues. Record how many finish, how many time out and how often the final page disagrees.

To find out how many real people an installation can serve, run a separate test with a real clock. Record when each person wanted to send, when they got a chance to send and when the answer arrived. If you always wait for one reply before sending the next request, a slow server will quietly reduce the number of requests you send it.

Run once with extra investigative reads and once without them. That tells you how much work the investigation itself creates.

[Back to the book](../README.md)
