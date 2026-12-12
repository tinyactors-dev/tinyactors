# Superstack lab

[Compare the inboxes](https://ta-verify.exe.xyz/lab) · [Read the first chapter](../../tutorial/01-first.md)

The browser runs [mail.mjs](mail.mjs) locally. Choose a policy, then inspect both histories. You can share the current settings by copying the page address. The worker model stores individual jobs and restores them from serialized data on redeployment. Gateway memory and simulated inboxes survive. No real messages are sent.

## Run the charts

From the monorepo root, with Node.js 24 and npm, install the binding pinned by the support workspace and run the checks.

```sh
(cd tinyactors-support && npm ci --omit=dev --ignore-scripts)
node tinyactors-verify/book/examples/superstack/check.mjs
```

The [harness](check.mjs) runs [Alice's driver](author.scxml) on TinyActors. It also exercises the [delivery worker](delivery.scxml) under a simulated clock. It checks 120 simulated campaigns covering five policies, two deployment choices, two edition choices, three audience policies and two kinds of loss. For each campaign it plays Charlie’s observations through the [SCXML monitor](expectation.scxml) and compares the findings against the mailbox audit. Three additional histories exercise unexpected, cancelled and late arrivals.

The simulation uses JavaScript for the campaign and gateway. It processes jobs in order, with unlimited capacity at each simulated batch. It does not benchmark 10,000 simultaneous actors, model real SMTP delivery or send an email. The [investigator](investigator.scxml) illustrates an optional read-only lookup for providers that support it.

## Try a change

In a local copy of the model, change the key on every attempt by appending a fresh sequence number. Predict which test will fail before running the harness. Then try keeping the key and shortening the provider's retention window.

[timeout.verify.mjs](timeout.verify.mjs) expresses a one-reader version using the designed Verify API. See the [fixture contract](../../reference/superstack.md) for names and defaults. The browser and Node checks work independently of that package.

## Verify a scheduling feature

[Chapters 13–15](../../tutorial/13-postpone.md) share one [monitor](embargo.scxml) between a [model](embargo.mjs) and an [authenticated HTTP client](verify.mjs). Try [the browser experiment](https://ta-verify.exe.xyz/postpone) or use the commands below from the monorepo root after installing the Node binding.

```sh
cd tinyactors-verify/book/examples/superstack
node --test embargo.test.mjs
node verify.mjs
```

To [check a service that’s already running](../../tutorial/15-accounts.md), use `node verify.mjs --config "$SUPERSTACK_CONFIG" --events`. The [episode](postpone.mjs) runs [Alice’s driver](postponing.scxml) through its [I/O processor](author.mjs). The [scenario module](running.verify.mjs) shows the same episode with the proposed command interface.

Run the failure control separately with `node verify.mjs --stale`. Expect exit 1 and an early email. The [reference server](reference.mjs) creates private test accounts. The [account guide](../../reference/accounts.md) covers a persistent deployment and using your own compatible service.
