# Test through the same tools an agent uses

[Book](../README.md) / Guides

Sometimes all you have is a running application and permission to use its tools. You can still test a promise like “when I report the issue I just read, I get the same issue back.”

The **Model Context Protocol**, or MCP, is one way an agent can discover tools and ask a service to run them. A tool call has a name like `get_issue` and arguments like `{ id: ... }`. The service returns an answer a program can read.

## Connect one client per person

Start with an isolated test installation. Give Ann, Bob and Cy separate clients so reading one person's updates won't consume someone else's. Keep login tokens inside the clients.

Below, `openClients` is a function you supply. It returns an object with `forRole(role)` to select the right client and `close()` to release them. Follow the two calls to `env.observe`. They're the facts the monitor gets to see.

```js
import { adapter } from '@tinyactors/verify'

export function tracker(openClients) {
  return adapter({
    capabilities: [],
    observations: [
      'call.report_issue', 'call.get_issue', 'call.triage', 'call.attach_workaround',
      'reply.filed', 'reply.counted', 'reply.issue', 'reply.triaged',
      'reply.noted', 'reply.failed', 'reply.refused'
    ],
    async open(env) {
      const clients = await openClients()
      async function call({ role, request, tool, args }) {
        const tag = { person: role, request }
        const client = await clients.forRole(role)
        env.observe('call.' + tool, { ...args, ...tag })
        const response = await client.callTool({ name: tool, arguments: args })
        const result = response.structuredContent
        if (response.isError || !result?.answer) throw new Error('Invalid tool result')
        env.observe('reply.' + result.answer, { ...result, ...tag })
        return result
      }
      return {
        call,
        async send({ type, event, data, role, request }, reply) {
          if (type !== 'urn:support') throw new Error('Unknown processor')
          const result = await call({ role, request, tool: event, args: data })
          reply(result.answer, result)
        },
        close: () => clients.close()
      }
    }
  })
}
```

The first observation copies the request. The second copies the structured answer. Both carry the same request number so the monitor can pair them up. If a tool can give an answer missing from the list above, add its event name before running that test. The [support tests](../../../tinyactors-support/test/stack.mjs) also show how to validate a response against the tool's advertised format.

## Start with the title example

In a copy of [the title test](../examples/support/title.verify.mjs), set the target to `tracker(openClients)`. Remove the lines that choose how to restart the service and how the classifier responds. Those controls aren't available through this connection. Use `--clock real --strategy sample`.

You can see a wrong issue number or a missing workaround. You can't see which database write caused the mistake. That's still enough evidence to give a maintainer a useful example.

This simple adapter waits for each reply. Set a timeout in the client so a dropped connection doesn't leave a test waiting indefinitely. Use a fresh installation for each independent run. If you're observing real customers, see [how to listen without making requests](production.md).

[Back to the book](../README.md)
