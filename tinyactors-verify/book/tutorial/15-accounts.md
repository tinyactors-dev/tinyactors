# 15. Verify a running Superstack

[Book](../README.md) / Tutorial · [Previous · Verify a fix before shipping](14-guard.md)

Imagine you’ve just deployed the postponement fix to staging. Superstack is up. Its workers are processing jobs. You have an author login and three subscriber logins. How do you find out whether Alice can trust the **Postpone** button?

Start by trying the check on a build where we know the button sometimes lies.

## Watch the verifier work

Open [Superstack · old build](https://ta-verify.exe.xyz/postpone?case=running-old) and press **Run verification**. Leave the page open for seven seconds.

The first line identifies the service and tells you when it started. The verifier signs in with the four test accounts and creates a private publication. Alice schedules a members-only post for three seconds from now, then moves it to six seconds from now. Both times come from Superstack’s clock.

Watch for the first email. Here’s a shortened example of what you might see.

```text
Confirmed    Alice asked for +6000 ms. Superstack promised +6000 ms.
Charlie      email +3010 ms
Finding      Charlie · early · email
Dana         email +3010 ms
Finding      Dana · early · email
```

At this point we already know the promise is broken. Why keep watching?

Dana unsubscribes. Eli takes her place. At the new release time, Charlie gets another email. His monitor reports a duplicate. Dana’s monitor remembers her early copy even though she’s since left. Checking only the people who are subscribed at the end would miss what happened to her.

Now run [Superstack · fixed build](https://ta-verify.exe.xyz/postpone?case=running). Look for three quiet inboxes at the first check. At the second check Charlie and Eli should each have one email. Dana should have none. The verifier also checks the web page, RSS feed, push notification and link preview.

Try the fixed build again. Compare **Connected** and **Publication** across runs. The same service can serve both visits. Each visit gets a different publication, so yesterday’s copy can’t be mistaken for a duplicate today.

The lab has two independently running installations of the book’s small [Superstack service](../examples/superstack/reference.mjs). The accounts and HTTP requests are real. The five outputs go to private test captures. No messages leave the installation. The verifier removes its publication at the end and leaves the service and accounts in place.

## Connect to your deployment

Suppose your staging team has given you the service address and four credentials. Keep them in a [private configuration file](../reference/accounts.md#configuration) on the machine running Verify. The example uses these names for the four logins.

| Login | What the verifier does with it |
|---|---|
| Alice | Creates the publication, schedules and postpones the post, then removes the publication |
| Charlie | Subscribes and stays until the end |
| Dana | Subscribes, leaves during the delay and still lets us check her inbox |
| Eli | Joins during the delay, in time for the new release |

Use a dedicated test tenant where delivery goes to captures. The verifier checks the four identities, roles and delivery setting before creating anything. Keep the credentials on your own machine. The hosted lab uses its own accounts.

Here’s the command you can run today. Install the [Node binding](../examples/superstack/README.md#run-the-charts) once, then start in the monorepo root.

```sh
cd tinyactors-verify/book/examples/superstack
export SUPERSTACK_CONFIG="$HOME/.config/superstack/accounts.json"
node verify.mjs --config "$SUPERSTACK_CONFIG" --events
```

This starts only the verifier. It needs a service that implements the [example HTTP contract](../reference/accounts.md#http-contract). If you use different routes or a separate mailbox provider, change the [adapter](../examples/superstack/verify.mjs) where it signs in, makes requests and reads subscriber histories. You can keep the episode and the two charts.

## What did we ask Verify to do?

The [scenario](../examples/superstack/running.verify.mjs) brings three pieces together. The **target** tells Verify how to reach the running system. The **driver** plays Alice. The **monitor** remembers what Superstack promised and checks what each reader could see.

```js
import { scenario, driver, monitor } from '@tinyactors/verify'
import { superstackHTTP } from '@tinyactors/verify/examples/superstack'
import { postpone } from './postpone.mjs'

export default scenario({
  target: superstackHTTP({ config: process.env.SUPERSTACK_CONFIG }),
  drivers: { Alice: driver('postponing.scxml') },
  monitors: {
    embargo: monitor('embargo.scxml', {
      by: ['post', 'reader'], start: 'scheduled'
    })
  },
  require: { confirmed: 1, 'done.embargo': 3 }
}, postpone)
```

Read `by` as “keep a separate memory for each reader of each post.” We start watching all three readers when Alice schedules the post. That includes Eli, who hasn’t subscribed yet. The last line requires a confirmed change and three completed checks. If we lose access to Dana’s inbox, the run can’t pass.

In the book’s proposed command line, you’d run this scenario with the same configuration variable set.

```sh
ta-verify run running.verify.mjs --clock real --events
```

The lab and the Node command above run the following [episode](../examples/superstack/postpone.mjs) directly with TinyActors. They work without the proposed package.

```js
export async function postpone(t) {
  await t.call('Charlie', 'subscribe')
  await t.call('Dana', 'subscribe')

  const { now } = await t.call('Alice', 'clock')
  const original = now + 3000
  const release = now + 6000
  await t.act('Alice', 'schedule', { due: original })
  await t.act('Alice', 'postpone', { due: release })

  await t.call('observer', 'collect', { through: original + 250 })
  await t.call('Dana', 'unsubscribe')
  await t.call('Eli', 'subscribe')
  await t.call('observer', 'collect', { through: release + 1000, final: true })
}
```

Follow the two calls to `t.act`. How does the second one know **which** post to move? [Alice’s chart](../examples/superstack/postponing.scxml) saves the post ID from the first HTTP reply. When it receives `postpone`, it sends that ID and the new time to its I/O processor. The processor makes the request as Alice. The test never has to guess a post ID.

The `observer` is a helper in the adapter. Each `collect` waits for the service clock to reach the requested time, then uses each reader’s login to fetch a history. It passes each newly observed insertion to [the monitor from chapter 14](../examples/superstack/embargo.scxml) as `visible`. Two polls can return the same email. Only two distinct insertions count as two emails.

## Decide what to ship

A failing run gives you a reader, a channel, and evidence of a broken promise. Save the result, deploy your fix and run the same command again. If the deployment address changes, point `SUPERSTACK_CONFIG` at its account file. Keep the monitor unchanged.

| Exit | What you learned |
|---|---|
| `1` | A violation was observed. Check the first finding and the observations just before it. |
| `3` | The evidence was insufficient. Check credentials, timing and capture coverage before retrying. |
| `0` | This visit passed through the seven-second deadline. A later duplicate remains possible. |

The running check leaves deployment timing to your team. To force a restart at a particular point, use the [disposable restart experiment](https://ta-verify.exe.xyz/postpone?case=stale). To watch existing production traffic without creating posts or changing subscriptions, use [a read-only observer](../guides/production.md).

---

[Account setup and adapter details](../reference/accounts.md) · [Choose another guide](../README.md)
