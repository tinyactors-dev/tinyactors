// The prototype, end to end, for each sample P:
//   1. P → P_t (gen.mjs), written to build/ as JavaScript, and imported;
//   2. P_t's type-level half: each Probe alias evaluated under fuel, and
//      compared with tsc's type for it;
//   3. P_t's functions run as P's checker (analysis.mjs): facts, hints, and
//      the step-0 counts;
//   4. P instrumented with its facts asserted, run under Bun beside plain P:
//      the same results, and no fact violated;
//   5. two controls with a rule switched off, which must violate facts, so
//      the harness is shown to catch an unsound analysis.
//
// bun run.mjs [--verbose]

import { mkdirSync, writeFileSync } from "node:fs";
import { fileURLToPath, pathToFileURL } from "node:url";
import { dirname, join } from "node:path";
import { readFileSync } from "node:fs";
import { generate, parse } from "./lib/gen.mjs";
import { analyze, representation } from "./lib/analysis.mjs";
import { instrument } from "./lib/instrument.mjs";
import { oracle } from "./lib/oracle.mjs";
import { T } from "./lib/t.mjs";
import * as runtime from "./lib/facts-runtime.mjs";

const here = dirname(fileURLToPath(import.meta.url));
const build = join(here, "build");
const verbose = process.argv.includes("--verbose");
const SAMPLES = ["orders", "checkout", "subscriptions"];
const FUEL = 20000;
mkdirSync(build, { recursive: true });

const out = [];
const say = (line = "") => out.push(line);

// ---------------------------------------------------------------- the prelude: TypeScript's utility types, through the same generator

const prelude = generate(parse(join(here, "lib/prelude.ts"), readFileSync(join(here, "lib/prelude.ts"), "utf8")), { isPrelude: true });
writeFileSync(join(build, "prelude.pt.mjs"), prelude.code);

const tsc = oracle(SAMPLES.map((name) => join(here, "samples", `${name}.ts`)));
say("# types as facts: the prototype's run");
say();
say(`tsc ${(await import("typescript")).default.version} on the samples: ${tsc.diagnostics.length === 0 ? "no errors" : tsc.diagnostics.join("; ")}`);

const totals = { params: 0, annotated: 0, reads: 0, slots: 0, proved: 0, checked: 0, recheck: 0, typed: 0, dynamic: 0, builtin: 0 };
let failures = 0;

for (const name of SAMPLES) {
  const path = join(here, "samples", `${name}.ts`);
  const file = parse(path, readFileSync(path, "utf8"));
  const generated = generate(file, { preludeAliases: prelude.aliases });
  const ptPath = join(build, `${name}.pt.mjs`);
  writeFileSync(ptPath, generated.code);
  const P_t = await import(pathToFileURL(ptPath).href);

  say();
  say(`## ${name}.ts`);
  say();
  say(`P_t: build/${name}.pt.mjs, ${generated.code.split("\n").length} lines of JavaScript`);

  // -------------------------------------------------------------- the type-level half
  if (generated.probes.length > 0) {
    say();
    say("| probe | P_t computes | tsc says | agree | fuel |");
    say("|---|---|---|---|---|");
    for (const probe of generated.probes) {
      const ours = T.run(FUEL, () => P_t.probes[probe]());
      const theirs = tsc.probe(path, probe);
      const same = ours.type.canon === theirs.type.canon || (ours.type === T.dyn && theirs.type === T.any);
      if (!same) failures += 1;
      say(`| ${probe} | \`${T.print(ours.type)}\` | \`${theirs.text}\` | ${same ? "yes" : "**no**"} | ${ours.exhausted ? `out of fuel at ${ours.spent}` : ours.spent} |`);
    }
  }

  // -------------------------------------------------------------- P_t as P's checker
  const R = analyze(P_t.A, { fuel: FUEL });
  const merged = mergeClaims(R);
  say();
  const byLayout = new Set([...R.insts.values()].map(($) => `${$.definition.name}(${$.params.map((param) => representation(param.value)).join(",")})`));
  say(`Checked in ${R.passes} pass(es); ${R.insts.size} copies of ${new Set([...R.insts.values()].map(($) => $.definition.name)).size} functions, ${byLayout.size} if copies were keyed by layout instead of allocation site; type-level work: ${R.counts.typeLevel} annotations evaluated.`);
  for (const $ of [...R.insts.values()].sort((left, right) => left.key.localeCompare(right.key))) {
    say();
    const params = $.params.map((param) => `${param.name}: ${representation(param.value)}`).join(", ");
    say(`- \`${$.definition.name}\` copy ${$.label}${$.entry ? " (entry)" : ""}: ${params || "no parameters"}; returns ${representation($.result)}`);
    for (const claim of [...$.claims.values()].sort(bySite)) {
      if (!verbose && claim.what === "builtin") continue;
      say(`  - ${claim.site} ${describeClaim(claim)}`);
    }
    for (const note of $.notes) say(`  - note: ${note}`);
  }
  if (R.hints.size > 0) {
    say();
    say("Hints:");
    for (const hint of [...R.hints.values()].sort(bySite)) say(`- ${hint.site}: ${hint.text}`);
  }

  // -------------------------------------------------------------- step 0's counts
  const counts = { params: 0, annotated: 0, reads: 0, proved: 0, checked: 0, recheck: 0, typed: 0, dynamic: 0, builtin: 0 };
  for (const definition of R.definitions.values()) {
    counts.params += definition.params.length;
    counts.annotated += definition.params.filter((param) => param.text).length;
  }
  for (const claim of merged.values()) if (claim.what === "read") counts[claim.mode] += 1;
  counts.reads = counts.proved + counts.checked + counts.recheck + counts.typed + counts.dynamic + counts.builtin;
  for (const key of Object.keys(counts)) totals[key] += counts[key];
  const slots = counts.proved + counts.checked + counts.recheck;
  totals.slots += slots;
  say();
  say(`Step 0: ${counts.annotated} of ${counts.params} parameters annotated; ${counts.reads} property reads (sites, all copies joined): ${slots} slots (${counts.proved} proved, ${counts.checked} after a check, ${counts.recheck} with a check of their own), ${counts.builtin} built-in, ${counts.typed} typed without a layout, ${counts.dynamic} dynamic.`);

  // -------------------------------------------------------------- soundness by execution
  const result = await execute(name, file, merged, "facts");
  failures += result.violations.length + result.mismatches.length;
  say();
  say(`Run under Bun, plain P and P with its facts asserted: ${result.scenarios} scenarios, ${result.mismatches.length === 0 ? "the same results" : `**${result.mismatches.length} different**`}; ${result.asserted} reads asserted, ${result.fallbacks} on the generic path, checks ${result.checksPassed} passed and ${result.checksFailed} failed; **${result.violations.length} facts violated**.`);
  for (const violation of result.violations.slice(0, 5)) say(`- violation: ${JSON.stringify(violation)}`);
  for (const mismatch of result.mismatches) say(`- different: ${JSON.stringify(mismatch)}`);
}

// ---------------------------------------------------------------- controls: an unsound analysis must be caught

say();
say("## Controls: the harness catches an unsound analysis");
say();
for (const [label, options, sample] of [
  ["no aliasing rule (a foreign call leaves layouts alone)", { noAliasRule: true }, "checkout"],
  ["casts trusted (`as Cart` is a fact)", { trustCasts: true }, "checkout"],
  ["no aliasing rule", { noAliasRule: true }, "subscriptions"],
]) {
  const path = join(here, "samples", `${sample}.ts`);
  const file = parse(path, readFileSync(path, "utf8"));
  const P_t = await import(pathToFileURL(join(build, `${sample}.pt.mjs`)).href);
  const R = analyze(P_t.A, { fuel: FUEL, ...options });
  const result = await execute(sample, file, mergeClaims(R), `control-${Object.keys(options)[0]}`);
  const caught = result.violations.length > 0;
  if (!caught) failures += 1;
  say(`- ${sample}.ts, ${label}: ${caught ? `caught, ${result.violations.length} violation(s), e.g. ${JSON.stringify(result.violations[0])}` : "**not caught**"}`);
}

say();
say("## Totals");
say();
say(`${totals.annotated} of ${totals.params} parameters annotated; ${totals.reads} property-read sites: ${totals.slots} slots (${totals.proved} proved, ${totals.checked} after a check, ${totals.recheck} with their own check), ${totals.builtin} built-in, ${totals.typed} typed, ${totals.dynamic} dynamic.`);
say(failures === 0 ? "\nEvery probe agrees with tsc, every fact held, every control was caught." : `\n**${failures} failure(s)**`);

const report = out.join("\n") + "\n";
writeFileSync(join(build, "report.md"), report);
process.stdout.write(report);
process.exit(failures === 0 ? 0 : 1);

// ---------------------------------------------------------------- helpers

function bySite(left, right) {
  const [leftLine, leftColumn] = left.site.split(":").map(Number);
  const [rightLine, rightColumn] = right.site.split(":").map(Number);
  return leftLine - rightLine || leftColumn - rightColumn;
}

function describeClaim(claim) {
  const layouts = (claim.layouts ?? []).map((layout) => `{${layout.join(", ")}}`).join(" or ");
  const value = typeof claim.value === "object" ? claim.value.in.map((item) => JSON.stringify(item)).join(" | ") : claim.value;
  switch (claim.what) {
    case "read":
      return {
        proved: `\`.${claim.key}\`: slot of ${layouts}, proved by construction; ${value}`,
        checked: `\`.${claim.key}\`: slot of ${layouts}, after a check; ${value}`,
        recheck: `\`.${claim.key}\`: check here, then slot of ${layouts}; ${value}`,
        typed: `\`.${claim.key}\`: ${value}, looked up (no fixed layout)`,
        builtin: `\`.${claim.key}\`: built-in`,
        dynamic: `\`.${claim.key}\`: dynamic (${claim.why ?? "?"})`,
      }[claim.mode];
    case "write": return `\`.${claim.key} =\`: ${claim.mode === "proved" ? "slot" : claim.mode}`;
    case "entry": return `entry check of \`${claim.key}\`${claim.text ? `: ${claim.text}` : ""} (${specText(claim.spec)})`;
    case "boundary": return `boundary check of \`${claim.key}\` (${specText(claim.spec)})`;
    case "tag": return `tag compare: ${claim.values.map((item) => JSON.stringify(item)).join(" | ")} as integers`;
    case "dispatch": return `switch on a tag: a jump table over ${claim.values.map((item) => JSON.stringify(item)).join(", ")}`;
    case "call": return `direct call of \`${claim.key}\` copy ${claim.copies.join(", ")}`;
    case "foreign": return `foreign call \`${claim.key}\`: escaped layouts stale after it`;
    case "cast": return `cast \`as ${claim.key}\`: dynamic`;
    case "element-check": return `element check (${JSON.stringify(claim.kind)})`;
    case "builtin": return `built-in \`${claim.key}\``;
    default: return JSON.stringify(claim);
  }
}

function specText(spec) {
  if (!spec) return "none";
  if (spec.value !== undefined) return `typeof ${JSON.stringify(spec.value)}`;
  if (spec.array) return "Array.isArray";
  return spec.any.map((option) => `{${option.keys.join(", ")}}`).join(" or ");
}

// Joins the claims of every copy at a site: the instrumented P has one copy
// of the code, so what it asserts must hold for all of them.
function mergeClaims(R) {
  const order = ["proved", "checked", "recheck", "typed", "builtin", "dynamic"];
  const merged = new Map();
  for (const $ of R.insts.values()) {
    for (const [key, claim] of $.claims) {
      const known = merged.get(key);
      if (!known) {
        merged.set(key, structuredClone({ ...claim }));
        continue;
      }
      if (claim.mode) {
        known.mode = order[Math.max(order.indexOf(known.mode), order.indexOf(claim.mode))];
        const layouts = new Map([...(known.layouts ?? []), ...(claim.layouts ?? [])].map((layout) => [layout.join(","), layout]));
        known.layouts = [...layouts.values()];
        if (JSON.stringify(known.value) !== JSON.stringify(claim.value)) known.value = "any";
        if (claim.spec && known.spec && JSON.stringify(claim.spec) !== JSON.stringify(known.spec)) {
          known.spec = { any: [...known.spec.any, ...claim.spec.any] };
        }
        known.spec ??= claim.spec;
      }
      if (claim.spec && claim.what !== "read" && JSON.stringify(claim.spec) !== JSON.stringify(known.spec)) {
        // copies that check differently at one entry: no single check is the fact
        known.spec = null;
      }
    }
  }
  return merged;
}

async function execute(name, file, claims, tag) {
  const plainPath = join(build, `${name}.plain.mjs`);
  const factsPath = join(build, `${name}.${tag}.mjs`);
  writeFileSync(plainPath, instrument(file, claims, { assert: false }));
  writeFileSync(factsPath, instrument(file, claims, { assert: true }));
  const plain = await import(pathToFileURL(plainPath).href);
  const facts = await import(pathToFileURL(factsPath).href);
  const lib = await import(pathToFileURL(join(here, "samples/lib/payments.mjs")).href);
  const { scenarios } = await import(pathToFileURL(join(here, "samples", `${name}.drive.mjs`)).href);
  const attempt = (run) => {
    try {
      return JSON.stringify(run());
    } catch (error) {
      // the message quotes the expression, which the instrumentation rewrote
      return `threw ${error.constructor.name}`;
    }
  };
  const mismatches = [];
  runtime.reset();
  const planned = scenarios(plain, lib);
  const asserted = scenarios(facts, lib);
  for (let index = 0; index < planned.length; index++) {
    const expected = attempt(planned[index][1]);
    const actual = attempt(asserted[index][1]);
    if (expected !== actual) mismatches.push({ scenario: planned[index][0], expected, actual });
  }
  return { scenarios: planned.length, mismatches, ...runtime.results() };
}
