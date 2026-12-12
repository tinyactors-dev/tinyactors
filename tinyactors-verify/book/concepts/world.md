# Who gets to know what?

[Book](../README.md) / Concept

A worker asks the gateway to send. The gateway accepts. Charlie gets his copy. The receipt never reaches the worker.

Three participants experienced the same minute differently.

| Participant | Evidence available |
|---|---|
| Delivery worker | A request and a timeout |
| Gateway | An accepted request under a delivery key |
| Charlie | One email |
| Verification monitor | The observations the experiment made available |

The **world** is the collection of people, services, clocks and communication paths surrounding the application. Modeling it lets a test control what each participant can know.

## Why the boundary matters

If the generator tells the worker which half of a call failed, it has given the worker a power the production service lacks. If the monitor trusts the worker's own list of unfinished jobs, a forgotten job can disappear from both sides of the comparison.

Give the application its normal inputs. Give the monitor independent evidence of the product promise. Give the investigator only queries its real counterpart could make.

The same boundary can support several tests. In a deterministic world a mailbox processor records every insertion. In production you might have only acceptance receipts. The structure of the test can stay familiar while the strongest justified claim becomes narrower.

[Run the two histories](https://ta-verify.exe.xyz/lab?size=3) and cover everything except the worker events. That restricted view is enough to explain why the next decision is hard.

[Back to the book](../README.md)
