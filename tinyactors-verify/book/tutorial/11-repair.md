# 11. Test an explanation

[Book](../README.md) / Tutorial · [Previous · Find out why a workaround disappeared](10-replay.md)

A useful way to think about the last experiment is to imagine a library.

A librarian corrects a book's title on the book itself. You can still find it by its shelf number. But if nobody updates the alphabetical index, looking up the new title may lead nowhere. Building a fresh index from the books would make the problem disappear.

That explanation fits all three clues from Cy's report. The new title was visible. The number worked. Rebuilding helped.

## Look for an index

The tracker divides the work between two charts. The [issue chart](../../../tinyactors-support/charts/issue.scxml) handles edits to one issue. The [project chart](../../../tinyactors-support/charts/project.scxml) helps place incoming reports. It keeps a shortcut from a component and title to an issue number.

In the version we're studying, a title edit can leave that shortcut pointing from the old title. Rebuilding creates it again from the current title. The classifier is a second way to find a match when the shortcut misses.

## Predict two changes

Imagine updating the shortcut as soon as Bob's title edit is safely stored. What would you expect to see in our table?

1. Both histories that opened a second issue should now add a report to the original.
2. All four requests for help from the classifier should disappear. Even the successful ones.

The second prediction is particularly useful. A better classifier could make the first prediction come true while leaving the broken shortcut in place.

## Compare with the teaching change

The browser lab shows the original application. The Verify course also describes a second edition for testing this idea. If you're following the code, copy [the title scenario](../examples/support/title.verify.mjs) to `reindexed.verify.mjs`. Change its target to `support({ edition: 'reindexed' })` and leave the people and checks alone.

```sh
ta-verify run reindexed.verify.mjs --strategy enumerate --out repaired
ta-verify inspect repaired
```

In this small experiment all 24 comparisons agree and the classifier gets no calls. The [fixture reference](../reference/support.md) describes exactly what changed. You can understand the result without running those commands.

## What would you tell Bob?

“The tracker sometimes loses the link between a title and its issue when you rename it. Until that's fixed, please share the issue number with the workaround.”

That's already useful to a maintainer. Before shipping a repair, we still need to know what happens when two issues get the same title or someone sends a report during an edit. Each question deserves its own small experiment.

---

[Next · Keep the desk open](12-long.md)
