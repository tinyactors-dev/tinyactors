# 3. Choose what a person can supply

[Book](../README.md) / Tutorial · [Previous · Give Ann and Cy a memory](02-people.md)

The two developers have a script. Now introduce alternatives without editing a chart.

Move Ann's report into a constant called `problem` above the scenario. Declare `drivers` alongside it and use the shorthand property `drivers` in the scenario options.

```js
const drivers = {
  ann: driver('reporter.scxml', { encounter: problem }),
  cy: driver('reporter.scxml', {
    describe: { minutes: 50 },
    link: { minutes: 50 }
  })
}
```

Use these three operations in the episode.

```js
const { id } = await t.act('ann', 'encounter')
await t.act('cy', 'open', { id })
await t.act('cy')
```

Run `ta-verify run first.verify.mjs --strategy enumerate --events`. The first two inputs are fixed. The last call asks Verify to choose an action Cy could take now. The active state is `reading`. Its transitions mention `describe` and `link`. Both have bindings. There are two complete runs.

Why supply `open` explicitly? Ann owns the only useful reference. Looking for an issue number in a global table would grant Cy knowledge they never acquired. The little handoff in the episode is an executable part of the story.

## Generate a value as well as an action

Add `integer` and `record` to the named imports from `@tinyactors/verify`. Use a shared description of possible time costs.

```js
const cost = record({ minutes: integer(49, 51) })
const cy = driver('reporter.scxml', { describe: cost, link: cost })
```

Use `cy` as the second entry in `drivers`. Enumerate again. You should see six runs. The final totals are 69, 70 or 71 minutes, each reachable by two routes. No expectation in your script had to change.

A generator for `counted` would be a mistake. Only the service gets to say it counted a report. Verify cannot tell from the spelling of a transition which side owns it. Register only inputs that a person or the surrounding world can supply.

## Read the boundary

| Value | Owner | Where it crosses |
|---|---|---|
| Problem and elapsed minutes | Developer | External driver input |
| Issue ID | Tracker | Response to Ann, then a link to Cy |
| Displayed title | Tracker | Response to Cy, retained in `issue` |
| Payload of a retry | Cy | Saved `report` sent again |
| Accepted cost | Catalog | Observation of a successful write |

For more than a handful of values, try `ta-verify run first.verify.mjs --strategy sample --runs 20 --seed 7`. The seed helps repeat a selection with the same inputs. Save a journal when a failure matters.

---

[Next · Put a fault in the world](04-world.md)
