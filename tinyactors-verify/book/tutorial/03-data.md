# 3. Let the reader choose what to do

[Book](../README.md) / Tutorial · [Previous · Give a reader a memory](02-people.md)

We left Cy in `reading`, with a choice between describing a problem and including a link. We could write a complete test for each choice. But what if we also want Cy to have lost 49, 50 or 51 minutes? We'd be copying a lot of the same story.

Let's tell Verify which parts may vary and keep the rest of the story in one place.

## Offer two actions

```js
const cy = driver('reporter.scxml', {
  describe: { minutes: 50 },
  link: { minutes: 50 }
})
```

Think of the object after the filename as a menu. It supplies two possible events and the information that goes with each. This menu lives outside the chart. The same chart can play another person with different choices.

When Cy has opened the issue, we can leave the final decision to Verify.

```js
await t.act('cy', 'open', { id: filed.id })
await t.act('cy')
```

Verify looks at the arrows out of the active state and the choices we've supplied. In `reading` the two lists agree. Back in `opening`, the chart was waiting for an answer from the tracker. Neither menu item was available then.

Notice what's missing from our menu. Cy can't choose to receive a successful receipt. The tracker gets to decide what answer it sends.

## Offer a few values

A **generator** describes values the test is allowed to choose. Here's one for Cy's time cost.

```js
import { driver, integer, record } from '@tinyactors/verify'

const cost = record({ minutes: integer(49, 51) })
const cy = driver('reporter.scxml', { describe: cost, link: cost })
```

`integer(49, 51)` includes both ends. `record` puts the selected number in an object. One possible result is `{ minutes: 50 }`, exactly the value we used before.

| Cy's choice | Possible totals after Ann's 20 minutes |
|---|---|
| Describe the issue | 69, 70, 71 |
| Include the link | 69, 70, 71 |

Trying every combination is called **enumeration**. Here there are six little stories. The rule from chapter 1 works for all six.

## Try a pair by hand

The [browser lab](https://ta-verify.exe.xyz/lab?case=variant) lets you choose a path yourself. Set **Maintainer** to `accept`, **Recovery** to `live` and **Classifier** to `pass`. Leave those three settings alone for now. Run once with `describe` and once with `link`. Find Cy's `call.report_issue` and see which version includes the ID.

We'll come back to the other controls when we need them. If you'd like to see how the pieces fit into a file, the [scenario reference](../reference/scenarios.md) has a complete example.

So far we've varied what a person does. What else can go wrong on the way to a receipt?

---

[Next · What if the database says no?](04-world.md)
