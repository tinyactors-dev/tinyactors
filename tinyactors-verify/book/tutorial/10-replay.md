# 10. Explain why a rebuild repairs an issue

[Book](../README.md) / Tutorial · [Previous · Send an investigator](09-investigate.md)

Bob makes the title more helpful and supplies a workaround. Cy opens Ann's link, copies the title and files a second occurrence. Support creates a fresh issue with no advice. Someone rebuilds the service from its catalog. Now the same steps work.

Treat recovery as an experiment. Open [title.verify.mjs](../examples/support/title.verify.mjs) and run it.

```sh
ta-verify run title.verify.mjs --strategy enumerate --out titles
ta-verify inspect titles
```

Bob can accept or rename. Cy can describe or link. The service can keep running, restart from its snapshot or rebuild from the catalog. The classifier can help or be unavailable. That gives **24** histories. The classifier setting is drawn even where the tracker never calls it. This lets us count the controls.

The episode checks Cy's view against Bob's actions before proceeding. A lost title or workaround would invalidate the experiment. [The repeat monitor](../examples/support/repeat.scxml) watches for a report matching what the reader saw. It remembers the request number and compares the receipt to the issue and advice.

| After a rename, reporting by displayed title | Classifier helps | Classifier unavailable |
|---|---|---|
| Live | Counted, consulted | Split, consulted |
| Restart | Counted, consulted | Split, consulted |
| Rebuild | Counted directly | Counted directly |

The other 18 histories pass. In two failing worlds a maintainer sees costs of 20 and 50 minutes on separate issues. In two passing worlds the classifier concealed a dependency. Its consultation is a diagnostic signal. The lost link and missing advice are the business failures.

```sh
ta-verify replay titles/failures/1.journal
ta-verify shrink titles/failures/1.journal --out short.journal
ta-verify replay short.journal
```

Keep the full table too. A small failing run tells an engineer how to see the symptom. The neighboring successes tell them where to look.

You can also [run the table directly on TinyActors](../examples/support/README.md#reproduce-the-recovery-table) to compare another checkout of the service.

## Form a prediction

A restart keeps a bad answer alive. Reconstruction from the same business data restores it. Direct links work throughout. A lookup table derived from titles explains all three facts. If the service updates it after triage, the two splits **and all four classifier calls** should disappear. Test both predictions.

---

[Next · Make the correction earn its keep](11-repair.md)
