# Show that a property had a chance to fail

[Book](../README.md) / Guides

Run [the title scenario](../examples/support/title.verify.mjs) with `--strategy enumerate`. An issue was filed in every run. That tells you almost nothing about the branch you came here to test.

## Count opportunities and outcomes separately

| Question | Expected in a complete course run |
|---|---:|
| Did Cy reach the matching report comparison? | 24 checks |
| Was the issue retitled and then described without an ID? | 6 histories |
| Did the model receive a request? | 4 histories |
| Did users lose the issue link? | 2 histories |
| Did those same users lose the advice? | 2 histories |

Do not sum the last two rows as independent incidents. Group them by run and request. Keep `require: { repeatChecked: 1 }` per episode. Requiring a classifier call per episode would condemn all direct hits and every run of the corrected build.

## Try three ways of fooling yourself

1. Omit Cy's last action. The scenario must go inconclusive. The check had no subject.
2. Give the monitor a constant wrong expected ID. An ordinary direct link should now fail. If it passes, check that the finding level is a failure and the transition actually ran.
3. Remove the unavailable-model alternative. The title split disappears and the table shrinks. Keep an explicit expectation for the scenario's size or its named combinations when the risk depends on that branch.

Run `ta-verify run title.verify.mjs --strategy enumerate --runs 1`. The first healthy history cannot clear the remaining frontier. Check for exit 3. For larger workloads, sample ordinary behavior and use guided search to reach missing edges. Revisit rare combinations with a small finite scenario.

## Make the check match the question

A branch can execute without proving a property. A chart can cover every transition while always using the same reporter. For “each reporter gets their own update,” require distinct recipients, a visit for each and a control visitor who never reported. Measure obligations opened, resolved and expired per recipient. Monitor names alone cannot express that distinction.

Keep the budget, fixture version and unexplored choices with every coverage claim. [Search and evidence](../concepts/search.md) explains the difference between finishing a tree and proving a general theorem.

[Back to the book](../README.md)
