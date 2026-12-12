# Drive a publishing agent through MCP

[Book](../README.md) / Guide

Imagine Alice asks a writing agent to publish her newsletter. The agent has a Model Context Protocol (MCP) tool called `publish`. When its connection drops it repeats the call. This is a second retry boundary, above the email gateway.

## Capture one intention

Give the draft a stable publication request identifier. Record that Alice authorized one send. Bind the agent driver to the documented tool input and retain the actual output.

```js
const request = { publication: 'field-notes', draft: 'tides', intent: 'publish-7' }
const first = await t.call('alice', 'publish', request)
if (first.answer === 'timeout') await t.call('alice', 'publish', request)
```

This sketch assumes an adapter that maps a transport timeout to a structured result. Keep credentials in the adapter. Use a private installation with a test gateway and synthetic subscriber accounts.

## Check two layers

A provider can deduplicate every retry of one post while Alice accidentally publishes two separate posts. Partition a second monitor by Alice's original intent. Track distinct published post identifiers linked to it. Ask whether both posts produced mail for Dana.

If the only available tools are `publish` and `listPosts`, you can still detect two published posts for the same authorized draft. You do not yet know what arrived. Mark the inbox question inconclusive until you can add an independent observer.

For a broader example with real tool calls, the [support lab](../examples/support/README.md) exercises the monorepo’s issue tracker in isolation.

[Back to the book](../README.md)
