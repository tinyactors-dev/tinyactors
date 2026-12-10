# tinyactors-core 0.7.0

### Summary

This release fixes long-running actor churn on fixed regions and expands fuel-gauge observability.

Both the system session index (`7d4d3d6`) and the host `session_map` (`1863001`) now use backward-shift deletion instead of tombstones. Previously, sustained actor turnover turned every `TA_NIL` slot into a tombstone until every lookup miss, including every spawn, linearly scanned all `session_capacity` slots. Terminated moved sessions are now swept from `host->moved`, and sparse `session_map` tables shrink or free when empty (`1863001`). Torture-bench likewise removes tombstones from `hib_find` and compacts its hibernation temp file (`7c78f2f`).

Fuel-gauge telemetry now exposes the remaining internal series: `ta_system_stats` adds `dropped_errors`, and `ta_otlp_add_stats` / `ta_host_metrics` add per-chart turns, system pending wakes, hibernations, wakes, dropped errors, and trace records, host segments and migrations, and telemetry encoder staging usage and limit, skipped records, and truncated attributes (`8d4db3f`). Host configuration wires `telemetry.spanMetrics` (default false) to call `ta_otlp_add_span_metrics` from `ta_host_metrics`, skipping about 41 KB for the duration histogram table per encoder when disabled. The ECMAScript datamodel adds `ta_datamodel_ecmascript_stats_get` and `ta_datamodel_ecmascript_stats` reporting `heap_bytes`, `heap_blocks`, `table_bytes`, `output_bytes`, and live/capacity counts for instances, payloads, iterations, charts, idle charts, and modules (`fa72a7c`).

Steady-state soak testing joins the torture chamber with 1-second progress output, JSONL logging, and `--otlp-dir` protobuf dumps (`135c63a`, `62e35fd`). A deterministic Callgrind instruction-count scaling gate (`86acf68`) fails if any host operation's instructions per call or bytes per actor grow past x1.35 across populations of 2,048, 16,384, and 131,072 (and 1,048,576 with `--full`); its first full `ta-bench` run stayed within x1.25 at 747 B an actor (`ccac777`).

### Upgrading

- `ta_system_stats` (`8d4db3f`): gained `dropped_errors` (`uint64_t` at offset 272), growing the struct from 272 to 280 bytes across `x86_64`, `aarch64`, and `wasm32`. Recompile callers against the updated headers; no source changes are required unless reading `dropped_errors`.

### API changes

**Added**

- function `ta_datamodel_ecmascript_stats_get`
- struct `ta_datamodel_ecmascript_stats`

**Changed**

- struct `ta_system_stats`

### Changes

**Added**

- expose fuel-gauge metrics and OTLP dump in torture bench (62e35fd)
- expose fuel-gauge OTLP metrics and wire spanMetrics (8d4db3f)
- expose live table and memory stats on ECMAScript datamodel (fa72a7c)
- add steady-state soak scenario and ban region tombstones (135c63a)

**Fixed**

- remove tombstones and compact hibernation store in torture bench (7c78f2f)
- replace session_map tombstones with backward shift and trim moved sessions (1863001)
- clear session index gaps with backward-shift deletion (7d4d3d6)
- mise run scale builds every layer ta-scale links, on a fresh checkout too (7a63ba1)
- test_otlp's fixed request at 0.6.0's scope version (524b25e)

<details>
<summary>Internal (2)</summary>

- the scaling gate's first full run on ta-bench, to a million actors (ccac777)
- a scaling gate that counts instructions, not time (86acf68)

</details>
