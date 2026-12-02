#!/usr/bin/env node
// oauth-verify: the verifier's command line (verify/README.md).
//
//   oauth-verify <target.xml> [--report DIR] [--junit FILE] [--replay RECORDING] [--json]
//                             [--ca FILE]... [--connect HOST:PORT=HOST:PORT]... [--charts A,B]
//   oauth-verify init <issuer-url> [--out FILE] [--ca FILE]... [--connect HOST:PORT=HOST:PORT]...
//
// Exit codes: 0 no claim failed; 1 a claim failed; 2 a contract violation, or
// the run could not complete (a descriptor that is not valid, a binding that
// cannot load, a network stopped by the target, a chart that did not finish).
import {mkdirSync, readFileSync, realpathSync, writeFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';

export const EXIT = {passed: 0, failed: 1, incomplete: 2};

const USAGE = `usage: oauth-verify <target.xml> [options]
       oauth-verify init <issuer-url> [--out FILE] [--ca FILE] [--connect HOST:PORT=HOST:PORT]

Runs the verifier charts for the target's roles and judges each claim:
passed, failed, not-claimed or not-observable.

  --report DIR      where to write evidence/verify-<name>.xml and
                    build/verify/<name>.html (default ./oauth-verify-report)
  --junit FILE      also write the verdicts as JUnit XML
  --replay FILE     judge a recorded production run again, sending nothing
                    (DIR/build/verify/<name>.recording.json of an earlier run)
  --json            print the report as JSON on stdout instead of a summary
  --ca FILE         a PEM trust anchor for the target's certificates (repeatable)
  --connect A=B     dial host:port B for host:port A, keeping URL and TLS name
  --charts A,B      run only these charts of the plan

Exit codes: 0 no claim failed, 1 a claim failed, 2 a contract violation or
the run could not complete.`;

function parse(args) {
  const options = {ca: [], connect: {}, positional: []};
  const takes = new Set(['--report', '--junit', '--replay', '--ca', '--connect', '--charts', '--out']);
  for (let index = 0; index < args.length; index++) {
    const arg = args[index];
    if (arg === '--json') options.json = true;
    else if (arg === '--help' || arg === '-h') options.help = true;
    else if (takes.has(arg)) {
      const value = args[++index];
      if (value === undefined) throw Error(arg + ' needs a value');
      if (arg === '--ca') options.ca.push(readFileSync(value, 'utf8'));
      else if (arg === '--connect') {
        const [from, to] = value.split('=');
        if (!from || !to) throw Error('--connect takes HOST:PORT=HOST:PORT');
        options.connect[from] = to;
      } else if (arg === '--charts') options.charts = value.split(',');
      else options[arg.slice(2)] = value;
    } else if (arg.startsWith('--')) throw Error('unknown option ' + arg);
    else options.positional.push(arg);
  }
  return options;
}

const counts = report => Object.values(report.verdicts).reduce((all, status) => ({...all, [status]: (all[status] || 0) + 1}), {});

/** Runs the command line; returns the exit code. */
export async function main(args, {stdout = process.stdout, stderr = process.stderr} = {}) {
  let options;
  try { options = parse(args); } catch (error) { stderr.write(error.message + '\n' + USAGE + '\n'); return EXIT.incomplete; }
  if (options.help) { stdout.write(USAGE + '\n'); return EXIT.passed; }
  if (options.positional[0] === 'init') {
    const address = options.positional[1];
    if (!address) { stderr.write(USAGE + '\n'); return EXIT.incomplete; }
    try {
      const {init} = await import('./init.mjs');
      const result = await init(address, {ca: options.ca, connect: options.connect});
      const out = resolve(options.out || result.name + '.xml');
      writeFileSync(out, result.text);
      if (options.json) stdout.write(JSON.stringify({file: out, name: result.name, issuer: result.issuer, resource: result.resource, roles: result.roles, features: result.features}) + '\n');
      else stdout.write(`${out}: ${result.roles.join(', ')} at ${result.issuer}; features ${result.features.join(' ') || '(none)'}\n`);
      return EXIT.passed;
    } catch (error) { stderr.write('oauth-verify init: ' + (error.message || error) + '\n'); return EXIT.incomplete; }
  }
  const descriptor = options.positional[0];
  if (!descriptor || options.positional.length > 1) { stderr.write(USAGE + '\n'); return EXIT.incomplete; }
  const out = resolve(options.report || 'oauth-verify-report');
  let report;
  try {
    const {verify} = await import('./run.mjs');
    report = await verify(descriptor, {ca: options.ca, connect: options.connect, charts: options.charts, replay: options.replay, out});
  } catch (error) {
    stderr.write('oauth-verify: the run could not complete: ' + (error.message || error) + '\n');
    return EXIT.incomplete;
  }
  if (options.junit) {
    const {junit} = await import('./junit.mjs');
    mkdirSync(dirname(resolve(options.junit)), {recursive: true});
    writeFileSync(resolve(options.junit), junit(report));
  }
  const failed = Object.entries(report.verdicts).filter(([, status]) => status === 'failed').map(([claim]) => claim);
  if (options.json) {
    stdout.write(JSON.stringify({target: report.target.name, roles: report.target.roles, verdicts: report.verdicts, entries: report.entries,
      unchecked: report.unchecked, violations: report.violations, network: report.network, paths: report.paths, report: out}) + '\n');
  } else {
    stdout.write(`${report.target.name}: ${JSON.stringify(counts(report))}, ${report.unchecked.length} unchecked, ${report.violations.length} contract violations; report in ${out}\n`);
    for (const claim of failed) stdout.write('  failed ' + claim + ': ' + report.entries.filter(entry => entry.claim === claim && entry.status === 'failed').map(entry => `${entry.chart}#${entry.state}: ${entry.observation}`).join(' | ') + '\n');
    for (const violation of report.violations) stdout.write('  violation ' + [violation.processor || violation.chart, violation.event, violation.direction].filter(Boolean).join(' ') + ': ' + violation.problems.join('; ').slice(0, 400) + '\n');
  }
  if (report.violations.length) return EXIT.incomplete;
  return failed.length ? EXIT.failed : EXIT.passed;
}

const invoked = process.argv[1] && (() => { try { return realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url)); } catch { return false; } })();
if (invoked) process.exitCode = await main(process.argv.slice(2));
