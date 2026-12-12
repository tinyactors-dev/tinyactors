---
name: running-bench-and-soak
description: "Runs and inspects workloads on tinyactors' two dedicated exe.dev hosts: ta-bench (quiet published benchmarks, memory sweeps, 2M gates) and ta-soak (scheduled steady-state soak testing and fuel-gauge dashboard). Use when running benchmarks, refreshing published memory or scaling tables, executing 2M stress/migration/snapshot/services gates, checking soak results, adding soak profiles, deploying to ta-soak, or deciding where to run long stability or performance work. Not for local unit tests, conformance runs, or fast mise run test checks."
---

# Running Benchmarks and Soak Tests on `ta-bench` and `ta-soak`

Tinyactors keeps two dedicated Ubuntu `exeuntu` VMs on exe.dev in Frankfurt (`2 vCPUs`, `8 GiB RAM`, tagged `tinyactors`) so performance measurements stay quiet and long-running soak tests do not burn CPU in an orb or block CI.

## Choose the right host

- Use **`ta-bench`** (`ta-bench.exe.xyz`, 60 GiB disk, repo checkout at `~/tinyactors`) for quiet, repeatable, single-tenant measurements: published memory sweeps (`examples/memory`), `tinyactors-core`'s `mise run scale --full --throughput`, and the 2M-actor `stress`, `migration`, `snapshot`, and `services` gates. Never run background daemons or concurrent jobs on `ta-bench`; timings taken beside other work are invalid.
- Use **`ta-soak`** (`https://ta-soak.exe.xyz`, private HTTPS proxy on port 8000, 25 GiB disk) for scheduled steady-state soak testing: multi-minute actor turnover, hibernation/wake churn against SQLite, fuel-gauge telemetry, and the live/historical dashboard. Never use `ta-soak` to produce published benchmark tables.
- Use your **local orb** for fast unit tests, conformance suites, `tinyactors-core`'s deterministic Callgrind `mise run scale`, and short (`10–30s`) local validation of `tools/soak/run-js.mjs`. Never leave a soak daemon or multi-hour soak loop running inside an orb.

## Access both hosts

Both hosts are reached through exe.dev's HTTP API (`POST https://exe.dev/exec`) authenticated by `EXE_API_KEY` from 1Password via `fnox.toml`. Wrap commands with `mise exec -- fnox exec -- ...` (or use the `mise run soak:*` tasks, which load `EXE_API_KEY` through `fnox` automatically).

- List VMs: `mise exec -- fnox exec -- ruby -I mise/lib -r soak -e 'puts Soak.exe("ls")'`
- Run a command on `ta-bench`: `mise exec -- fnox exec -- ruby -I mise/lib -r soak -e 'puts Soak.exe("ssh ta-bench \"<command>\"")'`
- Run a command on `ta-soak`: `mise exec -- fnox exec -- ruby -I mise/lib -r soak -e 'puts Soak.vm("<command>")'`

## Operating `ta-soak`

The soak runner lives in `tools/soak/` and deploys as a systemd service (`ta-soak.service`) under `/home/exedev/soak/current` with persistent run history in `/home/exedev/soak/data`.

- Check live status, cadence, host load, and recent ledger rows: `mise run soak:status`
- **`ta-soak` follows `origin/main` by itself.** `ta-soak-update.timer` runs `tools/soak/update.mjs` every 10 minutes: it fetches into the VM's checkout `~/soak/src` and, when a new commit changes what the bundle is built from (`tools/soak`, `tinyactors-core`, `tinyactors-napi`, `tinyxml`, the design assets, `mise`), waits until no run is active, pauses the scheduler, builds on the VM with `mise run soak:install`, and switches releases only once the new server passes its health check. A failed build leaves the running release alone and is retried when main moves on, or after 6 hours. A user's pause from the dashboard holds updates. `mise run soak:status` shows the updater's last result; its log is `journalctl -u ta-soak-update`.
- Deploy the orb's working tree by hand (for diagnosis; the next soak-relevant push to main replaces it): `mise run soak:deploy` (supports `--duration <sec>` and `--interval <sec>`). It also installs the updater units.
- **Two streams:** each profile runs on `main` (the deployed build of origin/main) and then on `release` (the latest published `@tinyactors/node` and `@tinyactors/wasm` from npm, passed to `run-js.mjs` with `--packages`), one slot per scheduled start. The updater installs a new npm `latest` into `~/soak/published/<version>` on its next tick, checks both packages load, and switches the `current` symlink; release runs show `sha=v<version>` in the ledger. `POST /api/trigger` takes `"stream": "release"`.
- **The public live view** is https://tinyactors.dev/watch/ (unlisted, noindex): `server.mjs` pushes signed events (`lib/publish.mjs`) to the presence server on `ta-presence`, which relays them to viewers; no viewer reaches `ta-soak`. `mise run soak:watch-key` sets or rotates the key on both VMs; `soak:status`'s `/api/status` has the publisher's last result under `watch`. See `website/docs/presence.md`, "Watching the soak".
- A restart keeps the cadence and rotation: the next run is the slot after the last recorded one, one interval after that run started. Use the dashboard's trigger for an immediate run.
- Provision the VM if missing: `mise run soak:vm`
- Run one profile locally for quick validation before deploying: `mise exec -- node tools/soak/run-js.mjs --runtime napi --datamodel ecmascript --duration 20` (for WASM add `--conditions=tinyactors-wasm --runtime wasm`; for high-population hibernated SQLite pass `--population 500000 --resident 2000 --store sqlite --disable-warning=ExperimentalWarning`)
- Run soak unit tests: `mise exec -- node --disable-warning=ExperimentalWarning --test tools/soak/test/soak.test.mjs`

The daemon rotates through five profiles defined in `tools/soak/lib/profiles.mjs`: `wasm-ecmascript`, `napi-ecmascript`, `napi-node`, `napi-ecmascript-tracing`, and `napi-hibernated-500k` (500,000 subscriptions with 2,000 resident and an ephemeral `node:sqlite` store). Default cadence is **5-minute runs every 30 minutes** (`SOAK_DURATION=300`, `SOAK_INTERVAL=1800`, ~16% duty cycle) so the VM stays idle most of the time. Use the dashboard at `https://ta-soak.exe.xyz` (or `POST /api/trigger`, `/api/pause`, `/api/resume`) for on-demand runs.

## Operating `ta-bench`

Run `ta-bench` when core's `mise run layout` changes, per-session or per-payload binding memory changes, a pinned runtime moves a major version, or after a release.

- Refresh `~/tinyactors` on `ta-bench` to the commit you are measuring and confirm nothing else is running (`uptime`, `ps aux`).
- Run programs strictly one after another, never in parallel:
  - Memory sweeps (10k to 2M; 4M resident does not fit in 8 GiB): in `tinyactors-napi`, `node examples/memory/main.mjs --counts 10000,100000,1000000,2000000 --csv examples/memory/results/<date>.csv` (and under `bun`, for both `node` and `ecmascript` datamodels); in `tinyactors-cpython`, `examples/memory/main.py` with the same counts. Commit the new dated CSV and keep earlier CSVs.
  - Core deterministic scaling report: `mise run scale --full --throughput` in `tinyactors-core` (writes `tools/scale/results/<date>.json`).
  - 2M binding gates: `mise run stress`, `mise run migration`, `mise run snapshot`, and `mise run services` in `tinyactors-napi` and `tinyactors-cpython`.
- When updating published tables (`examples/memory/README.md`, capacity guide, Python README, `website/content/guides/capacity.xml`), replace each table whole with its run date, machine signature, and versions. Never mix rows from two runs or two machines, and name the programs and machine in the commit message.

## Gotchas

- **Orb glibc vs exeuntu glibc:** Amp orbs run Debian glibc 2.41 while exe.dev VMs run Ubuntu glibc 2.39. Never copy `tinyactors-napi/build/tinyactors.node` from an orb to `ta-soak` or `ta-bench`; `mise/lib/soak.rb` builds a zero-dependency addon via `NodeAPI::Pack.build('x86_64-linux')` for portability.
- **Keep `ta-soak` idle between runs:** Never configure back-to-back continuous soak loops (`interval` near `duration`); keep `interval` at least several times `duration` unless actively diagnosing a failure, and verify zero stray soak processes remain on your orb.
- **QuickJS default 1 GiB `memoryLimit`:** Core caps QuickJS at 1 GiB by default (`TA_DATAMODEL_ECMASCRIPT_MEMORY_LIMIT_DEFAULT`). A 1M–2M all-resident `ecmascript` benchmark hits that cap unless `memoryLimit` is raised; 1M–2M hibernated runs stay near 200–350 MB RSS without raising it.
- **Host owns hibernation store deletion:** When using `Host(..., { store, resident })`, `Host` calls `store.delete(session)` after waking an actor (including wake-for-terminate). Calling `store.delete(id)` immediately after `host.terminate(id)` races the pending `WAKE` and causes `missing hibernated blob` handler errors.
- **No direct VM-to-VM networking:** exe.dev VMs sit on isolated `10.42.0.x` interfaces, so `ta-soak` cannot push directly to `ta-metrics` (`ta-metrics.exe.xyz`, Grafana/OTLP) over a private IP unless exposed via an authenticated HTTPS route (`OTLP_ENDPOINT`).
