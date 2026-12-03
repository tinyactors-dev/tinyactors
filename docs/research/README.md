# Research

Background research that informed designs in this repository, kept so it
does not need to be repeated. **Research notes are not decisions and not
instructions.** They record what other projects did and what their sources
say, with citations, as of the date on each note. Decisions live in ADRs,
plans in roadmaps, and possible future work in `docs/proposals/`.

| Note | Date | Used by |
|---|---|---|
| [Distribution in actor runtimes, in hindsight: Orleans, Akka, Erlang/Elixir](actor-runtime-distribution-hindsight.md) | 2026-09-24 | [distributed systems proposal](../proposals/distributed-systems.md) |
| [Handing trace records to a host: OTLP protobuf, OTLP JSON, OTel Arrow, a custom columnar layout](trace-handoff-formats.md) | 2026-09-24 | [napi ADR 0016](../../tinyactors-napi/docs/adr/0016-traces-leave-the-addon-as-otlp-protobuf.md) (Proposed) |
| [OpenTelemetry metrics and logs for an actor runtime](otel-metrics-and-logs-for-actors.md) | 2026-09-24 | [core ADR 0072](../../tinyactors-core/docs/adr/0072-metrics-are-counters-core-keeps-logs-are-records-it-already-writes.md) (Proposed) |
| [Observability: build or reuse? Where tracing's time goes, and what the OpenTelemetry SDK would cost instead](observability-build-vs-reuse.md) | 2026-09-24 | [napi ADR 0017](../../tinyactors-napi/docs/adr/0017-observability-owns-its-encoder-and-makes-off-and-sampled-out-free.md) (Proposed) |
| [Pluggable data models: how SCXML implementations let users bring one, and what it costs in napi](pluggable-datamodels.md) | 2026-09-25 | [napi ADR 0019](../../tinyactors-napi/docs/adr/0019-a-data-model-in-javascript-compiles-source-for-the-built-in-one.md) (Proposed) |
| [Loading actors on demand: how virtual-actor runtimes hold mail while an actor starts](loading-actors-on-demand.md) | 2026-09-25 | [napi ADR 0020](../../tinyactors-napi/docs/adr/0020-mail-for-an-unloaded-actor-waits-while-a-loader-brings-it-back.md) (Proposed) |
| [Durable Streams: what the protocol offers a web app built on tinyactors](durable-streams.md) | 2026-09-26 | nothing yet; related to the [replay persistence](../proposals/replay-persistence.md) and [distributed systems](../proposals/distributed-systems.md) proposals |
| [DASP: a session protocol for clients of durable actors, read for a tinyactors web app](dasp.md) | 2026-09-26 | nothing yet; related to [Durable Streams](durable-streams.md) and the [replay persistence](../proposals/replay-persistence.md) proposal |
| [tinyjs: a freestanding, strict-mode ECMAScript engine with resumable execution](tinyjs.md) | 2026-09-30 | nothing yet; design research for a possible sibling library and a default ECMAScript data model |
| [tinyjs, the small way: a CEK machine over the syntax tree](tinyjs-small.md) | 2026-09-30 | nothing yet; a competing design to [tinyjs](tinyjs.md), with the same goals and constraints |
| [Running other people's expressions: QuickJS, sandboxed JavaScript and rule languages, read for staticjs](staticjs-market.md) | 2026-10-14 | the [staticjs site](../../staticjs/site/)'s front page |
| [How command-line tools document themselves: nine docs sites](cli-docs-survey.md) | 2026-11-26 | the website's CLI section (`website/content/pages/cli*.xml`) |
| [QuickJS sessions in one context: a global object per session](quickjs-session-globals.md) | 2026-12-03 | the proposal ["ecmascript" is QuickJS; each runtime has a datamodel of its own](../proposals/ecmascript-and-runtime-datamodels.md), decision 3 |
