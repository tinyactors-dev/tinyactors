# 10. Find out why a workaround disappeared

[Book](../README.md) / Tutorial · [Previous · Ask a second reader to check](09-investigate.md)

Bob has found a way to run the examples. He gives the issue a clearer title and adds a **workaround**, a short piece of advice people can use while they wait for a proper fix.

> Run `mise run build` first.

Cy opens Ann's issue, reads Bob's new title and uses that exact title to report the problem again. We expect Cy's report to join the original issue. The receipt should include Bob's advice.

## Make the bug appear

Open [Choose a recovery path](https://ta-verify.exe.xyz/lab?case=variant). These four controls let you change one part of the story at a time.

| Control | Choose | Meaning |
|---|---|---|
| Maintainer | `rename` | Bob changes the title. |
| Reporter | `describe` | Cy copies the title without the issue number. |
| Recovery | `live` | The application keeps running. |
| Classifier | `unavailable` | The service that compares similar titles is offline. |

Press **Run experiment**. Look for `wrongIssue` and `missingAdvice`. Instead of adding a report to #1, the tracker has opened #2. Cy misses the workaround. Bob sees two small problems costing 20 and 50 minutes instead of one costing 70.

Change only `describe` to `link` and try again. It works. Interesting. The tracker can still find the right issue if you give it the number.

## Try two ways of starting over

Switch back to `describe`. Change **Recovery** to `restart`. Imagine closing a book with a bookmark in it. The application saves its working state and picks up where it left off. The problem survives.

Now try `rebuild`. This time the application reconstructs its working state from the records in the database. The problem disappears.

What information might differ between those two ways of starting again? Keep a guess in mind.

## Compare the rest of the possibilities

Choose [Compare all 24 histories](https://ta-verify.exe.xyz/lab?case=matrix) and run it. Each row is one trip through the story. There are two choices for Bob, two for Cy, three for recovery and two for the classifier. Multiplying them gives 24.

Find the six rows where Bob renamed the issue and Cy used the title. The tracker asked the classifier for help in four. In two of those the classifier found the original issue, hiding the problem. In the other two it was unavailable.

An exact title match should be easy. Why did the tracker need help at all?

The [test file](../examples/support/title.verify.mjs) checks that Cy really saw the new title and advice before trying the report. That rules out a simpler explanation. The changes were there to read. Something went wrong while looking up where to put the new report.

---

[Next · Test an explanation](11-repair.md)
