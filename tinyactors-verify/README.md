# TinyActors Verify

Verify simulates, fuzzes and shows any tinyactors application. An agent
calls `verify fuzz` (or the `verify` tool of `verify mcp`, an MCP
server on stdio) while it writes the charts; a person opens
`verify server` and acts in the simulation, breaks what the application
depends on, and watches cause and effect. Every part of the runtime
(services, people, promises, connections, choices) is a statechart run
beside the application's own.

The design is [the proposal](../docs/proposals/verify.md); how the parts
fit is [AGENTS.md](AGENTS.md). It is being built; nothing here is
released.

## Authoring a world

- [Driver actions and invoked choices](DRIVERS.md)
- [Subscribing monitors to domain events](MONITORS.md)
- [Action schemas and viewer controls](ui/README.md)
- [Fakes and application-defined replies](FAKES.md)
- [A museum kiosk that prints twice](worlds/tickets/README.md)
