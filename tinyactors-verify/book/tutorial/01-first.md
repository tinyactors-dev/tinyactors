# 1. Count the reports

[Book](../README.md) / Tutorial

Ann's agent loses twenty minutes getting the examples to run. It files a report. Cy's agent loses fifty minutes on the same problem. It reports the problem too.

A maintainer deciding what to fix sees a list sorted by cost. The useful answer is **one issue, two reports, seventy minutes**. You can test that promise before you know how the tracker stores a report.

## Set up the desk

Use Node.js 24, npm and a new working directory. The shell examples use a local installation.

```sh
mkdir tracker-workshop
cd tracker-workshop
npm init -y
npm install --save-dev @tinyactors/verify
export PATH="$PWD/node_modules/.bin:$PATH"
ta-verify init support desk
cd desk
```

You now have the [support examples](../examples/support/README.md). The bundled tracker speaks the Model Context Protocol (MCP), the interface agents use to discover and call tools. The course adapter runs the tool gateway in process. It supplies a private GitHub installation, three signed-in identities and an empty catalog. Leave the hosted service out of this exercise.

In a real session an agent may choose a tool from a description. Here you choose a particular tool so you can repeat the interaction exactly. Save this file as `first.verify.mjs` beside `reporter.scxml`.

```js
import { scenario, driver, monitor } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  drivers: { ann: driver('reporter.scxml') },
  monitors: { receipts: monitor('receipts.scxml') },
  require: { checked: 1 }
}, async t => {
  const filed = await t.act('ann', 'encounter', {
    repo: 'tinyactors-dev/tinyactors-napi',
    component: 'examples',
    kind: 'tooling',
    title: 'Examples fail on first run',
    minutes: 20
  })
  await t.call('public', 'get_issue', { id: filed.id })
})
```

Run it once.

```sh
ta-verify run first.verify.mjs --events
```

Read the relevant lines in order. The book abbreviates issue IDs to their final number in transcripts.

```text
ann     call.report_issue     20 min
catalog commit.filed          #1
ann     reply.filed           #1
public  reply.issue           #1   count 1   minutes 20
receipts checked              #1
PASS
```

Three things happened before the comparison. Ann asked, the catalog committed, and Ann received her receipt. Each can happen without the next. Keep them separate. A later chapter depends on losing just one of them.

## Make a passing run unconvincing

Temporarily remove the `get_issue` line and repeat the command. The verdict is now **inconclusive**. Ann still filed the issue. Nobody asked the server to show its count, so the monitor had nothing to compare. `require` caught that omission.

Restore the line. Keep the requirement. You have just tested the test's ability to complain when it did no work.

---

[Next · Give Ann and Cy a memory](02-people.md)
