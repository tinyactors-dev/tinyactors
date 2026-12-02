# Technical writing

The GitHub examples below are pinned to historical revisions where possible. Use them as the baseline for technical writing. The later Cultivated Engineer example shows the same habit of reporting an experiment, including what went wrong.

## Name the irritation that made the tool worth building

The `simple-gc` README says Dario got tired of reimplementing a garbage collector for every Lisp interpreter. Then it names the algorithm and says it stops execution during collection. The irritation gives the reader a reason to care about the implementation choices, including the costs. In a README, use that opening when the author supplied a real origin story. Otherwise start with the job the tool does. [simple-gc README](https://github.com/dhamidi/simple-gc/blob/1bf2026f48b76336618fde60162b09b5eb13145a/Readme.org)

## Show output that can surprise the reader

The `shpec` README describes the tool in one sentence, then shows a test script whose arithmetic assertion fails with an expected value of 2 and a result of 1. The transcript ends with exit status 1. The demonstration shows what the tool tells you when something breaks. In a tutorial, include the output that distinguishes success from a mistake and say which part the reader should look for. [shpec README](https://github.com/dhamidi/shpec/blob/3bb0d69dc93394b654849252667233f31882921d/README.org)

## Keep the reproduction short enough to hold in your head

Leader issue 7 repeats the same two steps under “Is” and “Should be.” Invoke Leader, then resize the terminal. The result is the only line that changes. Use this form when the setup is shared and the difference is the point. In a reference entry, an observed result or exact error can do more work than a paragraph of setup. [Leader issue 7](https://github.com/dhamidi/leader/issues/7)

## Say what the experiment still leaves open

In *Cursor without rules*, Dario starts with a question about whether instructions in an ordinary Markdown file are enough. Working software is one result. The agent repeatedly breaking the rule against mocks is another. He ends with a question for a follow-up trial. Keep the result that complicates the claim and end at the next thing you'd actually test. [Cursor without rules](https://blog.cultivated.engineer/p/cursor-without-rules)
