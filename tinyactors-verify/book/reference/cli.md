# Command line and run files

[Book](../README.md) / Reference · [Tutorial](../tutorial/01-first.md)

If you're following the story, [the lab](../examples/superstack/README.md) runs the charts directly. This page describes the commands used in the Verify code examples.

## Course project

This is the designed command interface. To run the example today, follow the lab link above. These shell commands put the local command on your path for the current terminal. The last two lines create a project with the charts and examples used throughout the book and move into it.

```sh
npm init -y
npm install --save-dev @tinyactors/verify
export PATH="$PWD/node_modules/.bin:$PATH"
ta-verify init superstack newsletter
cd newsletter
```

Try `ta-verify run timeout.verify.mjs --strategy enumerate --events`. You should see the two histories from [chapter 4](../tutorial/04-world.md), including the duplicate in the lost-reply history. An exit code of 1 means the test found a failure. If you want a first example that passes, save the [one-reader scenario](scenarios.md) as `first.verify.mjs` and run `ta-verify run first.verify.mjs`.

## Commands

Quote paths containing spaces. Relative output paths start from your working directory. Verify saves results in `.verify/` by default. Keep that directory out of version control because it can contain private evidence.

```text
ta-verify init superstack DIR
ta-verify run FILE [options]
ta-verify replay JOURNAL [--scenario FILE]
ta-verify shrink JOURNAL --out FILE
ta-verify inspect RUN
ta-verify resume CHECKPOINT --episodes N
ta-verify compare CHECKPOINT --left FILE --right FILE --view FILE
ta-verify observe FILE --feed URI
```

`init superstack` writes the [course project](../examples/superstack/README.md) into a new or empty directory. `run` executes episodes. `inspect` reads a run directory without starting the application. `resume` starts at a consistent checkpoint. `compare` forks the checkpoint, runs the two compatible scenarios with a common choice source and applies the view module to each branch. `observe` consumes an observation feed with all driver and investigator I/O disabled. See [production monitoring](../guides/production.md).

## Run options

| Option | Meaning |
|---|---|
| `--strategy sample\|guided\|enumerate` | Default `sample` |
| `--seed N` | Nonnegative safe integer. A generated seed is printed if omitted |
| `--runs N` | Independent run budget. Default one for sampling, 1,000 for enumeration |
| `--episodes N` | Repeat the episode N times in the same world, default one |
| `--steps N`, `--time D` | Override per-episode action and virtual time bounds |
| `--world NAME` | Keep one named world across episodes under the output root. Requires checkpoint support. Use `resume` for an existing name |
| `--checkpoint N` | Save a checkpoint every N completed episodes in a named world |
| `--out DIR` | New output directory for this run |
| `--fail-fast` | Stop scheduling further episodes after the first failure |
| `--clock real` | Use real time instead of virtual time |
| `--events` | Print normalized observations and emitted findings as they arrive |

Counts are positive integers. A named world requires one run. Enumeration requires finite domains, deterministic reconstruction and one episode per branch. Use real time only with sample or guided runs. Runtime limits and `require` apply even without `--fail-fast`.

## Run directory

| Path relative to `--out` | Contents |
|---|---|
| `summary.json` | Versions, bounds, seed, coverage counts, verdict, completed runs and remaining frontier |
| `findings.jsonl` | One collector record per emission, including confirmations, diagnostics and checks |
| `failures/1.journal` | Decisions, world identity, effect outcomes, timing and failure signature for the first distinct failure, then `2.journal` and so on |
| `checkpoints/N/` | Whole-world checkpoint after episode N when requested |

The journal identifies a failing monitor and event, its partition's logical origin and the condition violated. Shortening a run must preserve that signature. Verify tries deleting actions with their dependents, reducing domains and moving time toward boundaries. It keeps only reproducible trials. `shrink` returns a smaller witness where possible, with no guarantee of global minimality.

`replay` checks the original scenario and manifest. `--scenario` explicitly permits a changed target or scenario for a regression check. Choices must still bind. A missing event, changed domain or unavailable effect is divergence and the report names the first disagreement. An observed application reply that differs is evidence to compare. It cannot silently supply a new random decision.

## Comparison

`compare` restores two isolated copies of the same cut and runs one further episode in each supplied module. The target must accept the image or migrate it explicitly. Unchanged live roles and monitors require compatible chart data. Both sides start with the same available choices. When the contexts of later decisions disagree, Verify reports the first divergence. It never forces an invalid action.

`--view` takes a module whose default export is a synchronous pure function of the ordered observation array for that episode. Each element has `name`, `data`, `time`, `source` and `sequence`. Return a JSON value. Verify compares values structurally, preserving array order and ignoring object field order. A difference on comparable runs is a failure. The ordinary monitor verdicts still apply. See the [upgrade example](../guides/recovery.md).

## Observation feeds

`observe` loads the scenario's event dictionary, monitors and requirements. It skips the episode function and opens no target. A `file:` URI reads newline-delimited JSON to end of file. An `https:` URI accepts the same format as a stream. One ordered collector assigns consecutive sequence numbers beginning at 1 and nondecreasing millisecond offsets. Use a new interval after a break. For example, this complete file exercises [the mailbox monitor](../guides/production.md).

```jsonl
{"sequence":1,"time":0,"source":"audience","name":"expected","data":{"key":"p/42/u","version":1}}
{"sequence":2,"time":8,"source":"inbox","name":"mail.arrived","data":{"key":"p/42/u","version":1}}
```

The collector advances observation time as records arrive. Use a record with `name` equal to `"$tick"` and empty data to advance during quiet periods. Ticks carry a sequence and never reach charts. File time follows the recorded offsets. Live streams use elapsed real time at the collector. A gap, an unresolved required check at end of input or a disabled probe needed to decide a result makes the affected verdict inconclusive. A malformed record is an input error. Requirements apply to the entire interval. Use an external collector to rotate long streams at consistent boundaries.

## Exit status

| Code | Meaning |
|---|---|
| 0 | Command succeeded. All required checks ran and passed for verification commands |
| 1 | At least one confirmed failure, including a replay that reproduces it |
| 2 | Invalid input, unsupported capability, adapter error or harness failure |
| 3 | Inconclusive, including missing coverage, replay divergence or an unfinished enumeration |

A harness error takes priority over other statuses. A confirmed failure takes priority over inconclusive checks. `inspect` and `shrink` report whether their own work succeeded. Read the stored verification verdict separately.

[Next · Superstack fixture](superstack.md)
