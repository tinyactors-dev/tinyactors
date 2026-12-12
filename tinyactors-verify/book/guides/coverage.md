# Check that your test could have failed

[Book](../README.md) / Guides

Cy opens an issue. The page looks fine. The test ends. A green checkmark appears.

Did we test whether Cy got the workaround when reporting the problem? Cy never sent the report. A test can finish without ever asking the question it was written to answer.

## Ask for evidence that the comparison ran

In [the title test](../examples/support/title.verify.mjs), the monitor sends `repeatChecked` after comparing Cy's receipt with the issue Cy saw. The line `require: { repeatChecked: 1 }` asks for at least one such comparison in each story.

Try removing Cy's final action in a copy. The result should be **inconclusive**. That's the word Verify uses when it can't give a reliable yes or no. Restore the action, then deliberately give the monitor the wrong expected issue number. Even a direct link should now fail. Restore the monitor before continuing.

## Count the interesting cases

Open [the table of 24 histories](https://ta-verify.exe.xyz/lab?case=matrix). This is one way to measure **coverage**, which means keeping track of the situations your tests actually reached.

| Question | Answer for this version |
|---|---:|
| How many stories reached the receipt comparison? | 24 |
| How many included both a rename and a report by title? | 6 |
| In how many did the tracker ask the classifier for help? | 4 |
| In how many did Cy receive a different issue? | 2 |
| In how many did Cy lose the advice? | 2 |

The last two rows describe the same two visits. And you wouldn't want to *require* a classifier call in every visit. A direct link ought to work without one.

Remove the offline choice and you can make both failures disappear. The smaller table is a clue that the risk is still there. When you get a passing result, ask which choices were available and whether the test had time to try them.

See [what a passing run establishes](../concepts/search.md) for how to describe the limits of the result.

[Back to the book](../README.md)
