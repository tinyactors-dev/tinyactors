# 11. Make the correction earn its keep

[Book](../README.md) / Tutorial · [Previous · Explain why a rebuild repairs an issue](10-replay.md)

Follow the edits through [issue.scxml](../../../tinyactors-support/charts/issue.scxml) and [project.scxml](../../../tinyactors-support/charts/project.scxml). The issue knows its new title. The project has a shortcut from component and normalized title to issue number. Its ordinary `issue.changed` update maintains state. Reconstruction populates the shortcut using the current title.

Now make one intervention. Copy `title.verify.mjs` to `reindexed.verify.mjs` and replace the target line.

```text
target: support({ edition: 'reindexed' }),
```

The [reindexed edition](../reference/support.md) retains the component and sends the owning project a reindex request when the catalog acknowledges triage. The project removes the old mapping for this issue and installs the current one. This is an experiment under serial access.

```sh
ta-verify replay short.journal --scenario reindexed.verify.mjs
ta-verify run reindexed.verify.mjs --strategy enumerate --out repaired
ta-verify inspect repaired
```

Read the receipt. Cy should receive the original issue number and workaround. Read the checks. There should be 24 completed comparisons, zero splits and zero `classifierConsulted` emissions. Run one more control. Change the target the same way in a copy of `count.verify.mjs` and enumerate. The failed-write retry still produces an inflated receipt. The intervention accounts for a particular failure.

## Write the engineering handoff

> When a maintainer renames an open issue, a report using its displayed title can lose the issue's workaround during a classifier outage. Following the issue link avoids the split. Rebuilding from the catalog restores title lookup. Updating lookup after successful triage removes the split in all affected course cases.

Include the journals, the comparison table and the scope. A production change still needs decisions. What if two open issues acquire the same title? Can a second report reach the project before the update? What happens to an old snapshot missing the component? A fix that removes an index entry owned by another issue could introduce a worse bug.

Keep those questions as separate experiments with explicit answers agreed by the product owner. The small intervention gave you a reason to invest in the change. Shipping it requires a wider contract.

---

[Next · Keep the world running](12-long.md)
