# How much history does a property need?

[Book](../README.md) / Concepts

A receipt arrives with a count of three. What must you remember to judge it?

For one issue with serial writers and a complete commit stream, you need a count. If you also check total cost, keep a sum. Save the issue ID to avoid mixing customers' data and a commit position to help explain a mismatch. That is the entire data model of [the receipts chart](../examples/support/receipts.scxml).

In functional terms a monitor is a streaming reduction. Each observation transforms the current summary and may emit findings. SCXML also gives the summary a control state. Before the first filing the number zero means “no baseline.” After the first filing, a count is meaningful. A chart can express that difference with two states.

| Promise | Minimal useful memory under the stated assumptions |
|---|---|
| A serial receipt matches accepted reports | Count per issue |
| A retry preserves the request | Initial payload or canonical digest per pending operation |
| A reader gets the workaround they just saw | Reader, issue, displayed advice and matching request |
| Each reporter hears about a fix | Recipients still owed a notice per fix occurrence |
| No operation ID is ever used twice | An exact set or an equivalent durable uniqueness service |

The last row matters. Statecharts give you a place to keep memory. They do not bound the number of outstanding promises. A rule with “ever” in it can require an unbounded set. Shortening retention changes the rule. A probabilistic membership test can be useful for suspicion, but a false positive cannot establish a violation.

## Three different records

The **monitor state** answers the next question cheaply. A **journal** records decisions and external outcomes needed to reconstruct the experiment. A **finding** preserves evidence for a person. One cannot generally replace another. A counter cannot reconstruct the refused request. A complete journal is expensive to scan on every answer. A lone screenshot of a receipt says little about which writes committed.

Keep the summary small, make the important facts visible on a failure and give the journal a storage budget. [Partitioning](../guides/monitors.md) shows when one scalar stops being enough.

[Back to the book](../README.md)
