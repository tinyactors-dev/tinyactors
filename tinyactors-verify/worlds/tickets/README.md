# A museum kiosk that prints twice

One booking entitles a visitor to one admission ticket. A kiosk sends a print
job and waits two seconds for a receipt. If the receipt goes missing, it
retries once. How many tickets come out of the printer?

## Try the old kiosk

From the `tinyactors-verify` directory, with the package dependencies and
mise tools installed, run one short search.

```sh
mise exec -- node bin/verify.mjs fuzz worlds/tickets/broken.xml --seed 8 --horizon 10000 --budget 1 --no-keep
```

Expect exit code 1. The visitor collects booking M123 after one simulated
second. The printer issues a ticket, and the lossy link loses the receipt.
At three seconds the kiosk retries with a fresh job ID. Verify reports
**Two admission tickets for booking M123 from printer jobs M123-1, M123-2**.
One lost receipt suffices to reproduce the bug.

## Try the fix

```sh
mise exec -- node bin/verify.mjs fuzz worlds/tickets --seed 8 --horizon 10000 --budget 1 --no-keep
mise exec -- node test/tickets.test.mjs
```

The [default world](world.xml) uses the booking reference as the printer job
ID on every attempt. The printer recognises the second request and returns
another receipt for the original job. The test replays the old kiosk's
choices against this configuration. It checks that both requests arrived,
the printer issued one ticket, the monitor saw it and the kiosk completed.
The property allows zero tickets if the printer never receives either request.

Both worlds share the same name so a saved counterexample can be replayed
against the fix. The examples use `--no-keep` to leave saved findings alone.
Increase the budget in milliseconds to explore more seeds.

## Explore by hand

```sh
mise exec -- node bin/verify.mjs server worlds/tickets/broken.xml --paused
```

Open the URL printed by the server. In Faults, select the printer connection
and choose **Lose reply after execution** for the next request. Apply it
once. Select the visitor and **Collect a museum ticket**, enter a booking
such as G712 and run the clock through the retry.

## Adapt it to a new app

1. Load your application in [world.xml](world.xml). The [kiosk](app/kiosk.scxml)
   speaks only the ticket protocol. The old and fixed versions differ in
   one startup parameter, `stableJob`.
2. Connect external sends to a fake. The [printer](printer.scxml) remembers
   the jobs it has printed and sends a normal receipt to the requester.
3. Give the [visitor](visitor.scxml) an invoked chooser. The
   [action schema](actions.json) defines the booking field, reuses its
   definition with a local reference, and supplies examples to both the
   chooser and the manual form.
4. Subscribe to the durable effect that matters. The [monitor](single-ticket.scxml)
   reads the ticket list from each change event, even when the response
   was lost. On a duplicate it inspects the printer for the job IDs and
   reports the finding using the booking reference as its key.
