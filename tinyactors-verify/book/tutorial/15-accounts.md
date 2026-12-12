# 15. Connect the verifier to test accounts

[Book](../README.md) / Tutorial · [Previous · Verify a fix before shipping](14-guard.md)

In the last exercise we supplied a story about a faulty worker. Now we'll let a running service decide what happens. We'll use the same [monitor](../examples/superstack/embargo.scxml). Only the source of its evidence changes.

Superstack is a fictional product. The book includes a small [HTTP implementation](../examples/superstack/reference.mjs) of the scheduling feature so you can make real authenticated calls today. It runs in another process, stores accounts, subscriptions and jobs in SQLite, and wakes jobs on a real clock. Its mail, web, RSS, push and preview outputs are private capture records. Nothing goes to a real mailing list.

## Meet the test accounts

| Account | What it does | What we expect |
|---|---|---|
| Alice | Creates a private publication, schedules a post and postpones it | Receives a confirmation for the exact time requested |
| Charlie | Stays subscribed | Sees nothing early and gets one email |
| Dana | Leaves after the original time but before the new one | Gets no copy |
| Eli | Joins during the delay | Gets the new release with Charlie |

Each account has its own credential. The verifier reads each subscriber's own record of what became visible. Alice's scheduling screen cannot tell us what was delivered to Dana.

## Run it twice

Open [the test with the old worker](https://ta-verify.exe.xyz/postpone?case=stale) and press **Run verification**. The test takes about seven seconds. For the second run use [the fixed worker](https://ta-verify.exe.xyz/postpone?case=accounts).

We compress the morning to make the test practical. Three seconds takes the place of 09:00. Six seconds stands for noon. The observation window ends at seven seconds. No one changes the machine clock.

| When | What the verifier does |
|---|---|
| Start | Authenticates four accounts and creates a fresh publication. Charlie and Dana subscribe. |
| Before +3 s | Alice schedules a uniquely titled post, then postpones it. The verifier restarts the server with its database intact. |
| Just after +3 s | Reads all three subscriber histories. Dana leaves and Eli joins. |
| After +7 s | Reads again, checks every observation through the deadline, then removes the temporary publication. |

With the old worker, Charlie and Dana see an early email. Charlie later gets a second one. With the corrected worker, Charlie and Eli see the post on five channels and Dana sees nothing.

Notice what Dana tells us. A final subscriber list would leave her out. If we only checked current readers, we'd lose the witness who could tell us about the early mail.

## Run the same test from a terminal

Use Node.js 24 and the dependency installation from [chapter 14](14-guard.md). From the monorepo root, change into the example directory. Run these separately. The first command deliberately exits with a failure.

```sh
cd tinyactors-verify/book/examples/superstack
node verify.mjs --stale
```

```sh
node verify.mjs
```

The [client](../examples/superstack/verify.mjs) prints a verdict, findings and a trace. Exit `1` means a broken promise. Exit `0` means this run passed. Exit `3` means the run could not establish a verdict. An expired credential, a missed timing window or an incomplete response deserves investigation.

## Keep the check in your build

From the example directory run the [two-build regression test](../examples/superstack/accounts.test.mjs). Allow about fifteen seconds for both histories.

```sh
node --test embargo.test.mjs accounts.test.mjs
```

The old build must still demonstrate an early email and a duplicate. If a change accidentally disconnects the observer, that part of the test fails too. The fixed build must pass with complete evidence. An inconclusive run stops the check so you can investigate before shipping.

## Bring up a persistent test installation

Keep the service running while changing the verifier. In one terminal, from the same example directory, run the following.

```sh
export SUPERSTACK_TEST_DIR="$(mktemp -d)"
node reference.mjs
```

The server listens on a loopback port and prints a command containing the path to a private configuration file. In a second terminal in the example directory, run the printed command. It will look like this.

```sh
node verify.mjs --config /path/to/private/accounts.json
```

This time the client only has an HTTP address and four credentials. It leaves the running service alone, so this mode checks scheduling and audience changes without forcing a redeploy. Run it again. The same accounts should work with a different post and a fresh publication each time.

Stop the server with Ctrl+C. Keep the private directory if you want to reuse its accounts. Start it with the same directory and use its updated configuration. Delete that test directory when the experiment is over.

## Point it at your own staging service

Use a dedicated capture-only installation. Set up the four test identities with the roles above, then follow the [account configuration and HTTP contract](../reference/accounts.md). That page shows which requests to map if your service uses different routes or a separate mailbox provider. Keep credentials outside the checkout and the book server. The hosted page accepts no credentials or target URL.

The client checks membership changes through public requests. Its evidence is only as good as the channel readers you give it. To claim that a real RSS feed or cached preview never leaked, capture those surfaces independently throughout the window. A single successful fetch at noon can't establish what someone saw at 09:00.

---

[Configure a staging run](../reference/accounts.md) · [Choose another guide](../README.md)
