# Worked rewrites

Every before-and-after pair below was written for this skill. The source links identify the facts behind the example. Drafts in first person can use that perspective when the author is describing an experience or decision they actually supplied.

## Homepage

**Before**

> tinyactors makes asynchronous workflows reliable with statecharts.

**After**

> Bob asks the model to summarize a 300-page contract. At 30 seconds the session gives up and goes back to idle. Fifteen seconds later, the reply comes in anyway.
>
> Which question does it belong to?
>
> In the tinyactors example, the reply carries the number of the turn that requested it. That turn is over, so the session drops the reply.

A timed example gives the claim a boundary. The question points to the turn number, which is the detail that resolves it. On a homepage, follow the example with what the library does and an action the reader can take. [Chat example output](../../../../website/examples/agent-session/output.txt)

## README

**Before**

> shpec provides effective reporting and simplifies testing POSIX shell scripts.

**After**

> shpec runs RSpec-style tests for POSIX shell scripts. Run `shpec -f my-script-shpec.sh`. In this example, the arithmetic check expects 2 and gets 1, so shpec prints both values and exits with status 1.

The command and its result show what the reader gets. Later sections can explain installation, flags, and defaults without having to resell the tool. [shpec README](https://github.com/dhamidi/shpec/blob/3bb0d69dc93394b654849252667233f31882921d/README.org)

## Weekly update

**Before**

> I learned that I should focus more on revenue-generating activities next cycle.

**After**

> Giving workshops turned out to be the thing that brought in the most revenue.
>
> They weren't in the plan.
>
> This time I'm scheduling one workshop a week, with breaks for the holidays and the trip to Budapest.

The short middle paragraph earns its place because it changes how you read the result. The last line says what changes in the calendar. [100% completion, review and repeat](https://adventure.dario-hamidi.de/p/week-202341-100-completion-review)
