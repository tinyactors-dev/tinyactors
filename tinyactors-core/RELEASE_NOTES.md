# tinyactors-core 0.6.0

### Summary

This release makes the "ecmascript" datamodel, QuickJS, cheaper and gives it modules. The bindings released with it run every "ecmascript" chart on QuickJS and give each runtime a datamodel of its own; core's part is QuickJS, the image, and a host that refuses a chart whose datamodel it does not register.

Every QuickJS session is now a global object of its own in the host's one context, with its chart's functions on a prototype made once per chart (5963023). A chart whose scripts declared a name used to cost a context of its own, about 58 KB a session; a chart with 100 functions now costs 692 B of QuickJS heap a session. A host makes no QuickJS runtime until its first chart is attached: 0 B of heap instead of 104,429 B, and about 1 us instead of 0.8 ms to make and free the datamodel. The default realm is now named shared (94d29f0).

An image (version 2) stores the `.mjs` modules a portable chart declares with a chart-level `<script src>`, once per image (7145f7a); QuickJS loads them at attach, and an import resolves only among the image's modules (7eff6cf). `tinyactors check` refuses a module that fails to load, and inspect and disassemble list them. `ta_host_add_image` now takes a struct and says, in text, why a chart cannot attach (317a5b9).

Core also reads a snapshot without a host: `ta_system_read`, and a snapshot reader that answers the snapshot.* requests, with spans named and placed on the wall clock. `tinyactors run` no longer writes past its list of I/O processors when a config names more of them than its top-level keys plus one (1c16efd), and core ships its MCP tool catalog (9637eb1).

### Upgrading

The upgrader in this repository, run as mise run upgrade -- PATH (tools/upgrade/README.md), rewrites the C changes below and reports what needs a hand.

- `ta_host_add_image` takes a `const ta_host_image_input *` (the image's bytes and a `ta_buffer` for the refusal's text) instead of `ta_bytes` (317a5b9): `ta_host_add_image(host, bytes, &segment)` becomes `ta_host_add_image(host, &(ta_host_image_input){bytes, &error}, &segment)`, with `error` a buffer you lend, or `{0, 0, 0}`. A chart whose datamodel the host does not register is refused with `TA_ERROR_UNSUPPORTED` and a text naming both.
- `ta_datamodel_chart` and `ta_system_setup` gain an `error` field, a `ta_buffer *` (317a5b9): a datamodel's chart_attach writes its refusal there. Both structs grow; rebuild against the new headers.
- `TA_DATAMODEL_ECMASCRIPT_REALM_AUTO` is removed: write `TA_DATAMODEL_ECMASCRIPT_REALM_SHARED` (the default), a value of the enum `ta_datamodel_ecmascript_realm`, and `--realm shared` for `--realm auto` (94d29f0).
- `ta_image_info` gains `module_count` and `ta_system_stats` gains `ticks_per_second` and `wall_ns`: both change size and offsets; rebuild.
- A QuickJS script that declares a function inside a transition's `<script>` keeps its actor resident, since the function is the session's; move it to a chart-level `<script>` if the actor must hibernate (5963023).
- The conformance driver's `datamodel` is "quickjs" or a runtime's own ("node", "browser", "python"); "native" and the realm "auto" are refused with -32602 (8a8495d). Adapters map their runtime datamodel to its new name.
- In the shared realm a session's global is no longer frozen: a sloppy assignment in a script creates a variable of the session instead of failing (5963023). Declare session state with `<data>`.
- Stored data: QuickJS hibernation blobs and the QuickJS datamodel's snapshot state written before this release are refused with `TA_ERROR_INVALID` (blob format 3, snapshot version 3; 5963023). Wake or restore them with the release that wrote them, and terminate or migrate the actors first. Images still load, version 1 included: it opens with no modules.

### Breaking changes

- the driver's datamodels are quickjs and the runtime's (8a8495d)
- ta_host_add_image says why a chart cannot attach (317a5b9)
- the realm REALM_AUTO is REALM_SHARED, an enum; --realm shared (94d29f0)
- QuickJS sessions are globals of one context; a session's state is its own (5963023)

### API changes

**Removed**

- constant `TA_DATAMODEL_ECMASCRIPT_REALM_AUTO`

**Added**

- constant `TA_EXPRESSION_MODULE`
- constant `TA_TRANSITION_EXTERNAL`
- constant `TA_TRANSITION_INITIAL`
- constant `TA_TRANSITION_INTERNAL`
- function `ta_host_snapshot_reader_open`
- function `ta_host_snapshot_reader_request`
- function `ta_host_snapshot_reader_size`
- function `ta_host_snapshot_region`
- function `ta_host_trace_history`
- function `ta_image_module`
- function `ta_image_module_by_key`
- function `ta_image_transition`
- function `ta_image_transition_count`
- function `ta_image_transition_event`
- function `ta_image_transition_targets`
- function `ta_system_actor_mailbox`
- function `ta_system_actor_name`
- function `ta_system_actor_timers`
- function `ta_system_read`
- function `ta_system_trace_kept`
- opaque `ta_host_snapshot_reader`
- struct `ta_actor_queued`
- struct `ta_actor_queued_array`
- struct `ta_actor_timer`
- struct `ta_actor_timer_array`
- struct `ta_host_image_input`
- struct `ta_host_snapshot_reader_input`
- struct `ta_host_snapshot_request`
- struct `ta_host_trace_history_input`
- struct `ta_image_module_info`
- struct `ta_trace_kept`
- struct `ta_transition_info`
- constant `TA_DATAMODEL_ECMASCRIPT_REALM_SHARED`
- enum `ta_datamodel_ecmascript_realm`

**Changed**

- function `ta_host_add_image`
- struct `ta_datamodel_chart`
- struct `ta_image_info`
- struct `ta_system_setup`
- struct `ta_system_stats`

### Changes

**Added**

- tinyactors check attaches the image to quickjs; inspect and disassemble show modules (203b7cb)
- an "ecmascript" chart's modules load at attach, from the image (7eff6cf)
- image version 2: the module table; the compiler stores a chart-level .mjs src (7145f7a)
- one MCP tool catalog in core; the Node server lists and forwards it (9637eb1)
- a snapshot reader that answers requests, with no host (559b253)
- a snapshot's spans on the wall clock, through each system's own clocks (66f4ef7)
- a snapshot's trace history names what it can, as the Inspector does (dde6db7)
- read a snapshot without a host (e7a868e)

**Fixed**

- allow strncmp in the ECMAScript library's symbol check (57c68a9)
- tinyactors run sizes its I/O processors by the config's ioProcessors (1c16efd)
- test_otlp's fixed request at 0.5.0's scope version (35a4465)

**Performance**

- QuickJS's runtime is made at the first chart attached (1763f95)

<details>
<summary>Internal (13)</summary>

- drop the torture dashboard's headless Chrome layout test (17c6722)
- the torture dashboard's test stops its bench before Chrome (6bd808b)
- the torture dashboard's test ends Chrome's whole process group (5b5815d)
- the torture dashboard's test retries removing Chrome's profile (adc9888)
- scenarios for portable modules (a088837)
- a portable chart with modules, the fixture every implementation runs (1b9c81f)
- a module's state is the host's: never stored, evaluated again on restore (6c9ebad)
- commit the image-v1 transcript's image, which .gitignore hid (d54eb3b)
- the ECMAScript header says what a fresh review found (80644b4)
- the ECMAScript datamodel's prose describes session globals (4254473)
- vendor-quickjs applies third_party/quickjs.patch (9c13c47)
- tinyactors run's I/O processors at every count around its sizes (6bc0a9a)
- ADR 0020, core reads snapshots: a restored host that never runs (proposed) (426f81a)

</details>
