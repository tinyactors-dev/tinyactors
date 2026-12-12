# Drive a service through MCP alone

[Book](../README.md) / Guides

Use an isolated endpoint with a fresh store. Supply a factory that returns a connected MCP client per identity, including a separate anonymous client. Test the transport using the same protocol version and authentication flow an agent uses. Keep access tokens in the client.

## Normalize at the edge

This small adapter supports the title experiment's participant observations. `openClients` supplies `forRole(role)` and `close()`. The result of `callTool` is an MCP response. Extend the dictionary to cover every answer reachable in your scenario.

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

Use `--clock real` and remove the recovery and classifier choices in a copy of [the scenario](../examples/support/title.verify.mjs). Use `--strategy sample`. This synchronous round trip suits one outstanding operation. Bound client timeouts and validate structured content against the advertised schema. The [support test stack](../../../tinyactors-support/test/stack.mjs) includes client-side validation and HTTP examples.

You can still catch a wrong issue or missing advice. You cannot locate the exact write that split the issue. If the remote read is eventually consistent, choose and document a visibility window. Never compensate by granting the reader a database connection.

A remote target shared between runs breaks independence. Provision one disposable installation per run or explicitly treat the session as one continuing experiment. Keep the [passive mode](production.md) for observing a live installation.

[Back to the book](../README.md)
