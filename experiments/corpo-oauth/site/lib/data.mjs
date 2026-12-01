// What the site shows, read from the project's own files: the claims ledger
// (inspector/data/progress.xml, written by build-progress.py), the charts, the
// scenarios, the test stages and the verifier's coverage and evidence. Every
// reader is cached by the file's modification time, so a rebuild on the VM
// shows up without a restart.
import {existsSync, readFileSync, readdirSync, statSync} from 'node:fs';
import {join} from 'node:path';

export const project = new URL('../../', import.meta.url).pathname.replace(/\/$/, '');

const cache = new Map();
function cached(files, compute) {
  const key = files.join('|');
  const stamp = files.map(file => existsSync(file) ? statSync(file).mtimeMs : 0).join(',');
  const hit = cache.get(key);
  if (hit && hit.stamp === stamp) return hit.value;
  const value = compute();
  cache.set(key, {stamp, value});
  return value;
}

const attr = (text, name) => { const match = new RegExp(`\\s${name}="([^"]*)"`).exec(text); return match ? decode(match[1]) : ''; };
export function decode(text) {
  return String(text).replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&apos;/g, "'").replace(/&#(\d+);/g, (_, n) => String.fromCodePoint(Number(n))).replace(/&amp;/g, '&');
}
const plain = xml => decode(xml.replace(/<[^>]+>/g, '')).replace(/\s+/g, ' ').trim();

// The claims ledger: specifications, claims with their status, implementation
// links and scenario cases, and the actors (charts) the ledger counts.
export function ledger() {
  const file = join(project, 'inspector/data/progress.xml');
  return cached([file], () => {
    const text = readFileSync(file, 'utf8');
    const root = /<i:progress[^>]*>/.exec(text)?.[0] || '';
    const specs = [...text.matchAll(/<s:spec [^>]*\/>/g)].map(([tag]) => ({id: attr(tag, 'id'), title: attr(tag, 'title'), url: attr(tag, 'url'), role: attr(tag, 'role')}));
    const claims = [];
    for (const [, open, body] of text.matchAll(/(<c:claim [^>]*>)([\s\S]*?)<\/c:claim>/g)) {
      const implementation = [...body.matchAll(/<h:a rel="implementation" href="([^"]*)"/g)].map(([, href]) => decode(href));
      const tests = [...body.matchAll(/<c:test [^>]*\/>/g)].map(([tag]) => ({id: attr(tag, 'id'), href: attr(tag, 'href'), profiles: attr(tag, 'profiles'), status: attr(tag, 'status')}));
      const quote = /<h:blockquote>([\s\S]*?)<\/h:blockquote>/.exec(body);
      const reason = /<c:reason>([\s\S]*?)<\/c:reason>/.exec(body);
      claims.push({
        id: attr(open, 'xml:id'), spec: attr(open, 'spec'), status: attr(open, 'status'), applicability: attr(open, 'applicability'),
        heading: attr(open, 'heading'), implementedIn: attr(open, 'implemented-in'), profile: attr(open, 'profile'),
        text: quote ? plain(quote[1]) : '', reason: reason ? plain(reason[1]) : '', implementation, tests,
      });
    }
    const actors = [...text.matchAll(/<i:actor [^>]*\/>/g)].map(([tag]) => ({id: attr(tag, 'id'), states: Number(attr(tag, 'states')), claims: Number(attr(tag, 'claims')), compatibility: attr(tag, 'compatibility') === 'true'}));
    const byId = new Map(claims.map(claim => [claim.id, claim]));
    return {generated: attr(root, 'generated'), mode: attr(root, 'mode'), fingerprint: attr(root, 'fingerprint'), integrityCurrent: attr(root, 'integrity-current') === 'true', specs, claims, byId, actors};
  });
}

export function claimCounts() {
  const {specs, claims} = ledger();
  const rows = specs.map(spec => ({spec, green: 0, yellow: 0, grey: 0, total: 0}));
  const index = new Map(rows.map(row => [row.spec.id, row]));
  const total = {green: 0, yellow: 0, grey: 0, total: 0};
  for (const claim of claims) {
    const row = index.get(claim.spec);
    for (const target of [row, total]) if (target) { target[claim.status] = (target[claim.status] || 0) + 1; target.total++; }
  }
  return {rows: rows.filter(row => row.total), total};
}

// Each chart of charts/: its states, the claims it implements (its own
// specification links, and the assessments' implementation links into it),
// and the scenario cases of those claims.
export function charts() {
  const directory = join(project, 'charts');
  const files = readdirSync(directory).filter(name => name.endsWith('.scxml')).sort();
  return cached([join(project, 'inspector/data/progress.xml'), ...files.map(name => join(directory, name))], () => {
    const {claims, byId} = ledger();
    return files.map(file => {
      const name = file.slice(0, -6);
      const source = readFileSync(join(directory, file), 'utf8');
      const states = [...source.matchAll(/<(state|parallel|final)\b[^>]*\sid="([^"]+)"/g)].map(([, kind, id]) => ({kind, id}));
      // A description: the README's actor ownership table, else a comment
      // before the <scxml> element or right after its start tag.
      const head = /^(?:<\?xml[^>]*\?>\s*)?(?:<!--([\s\S]*?)-->\s*)?<scxml\b[^>]*>\s*(?:<!--([\s\S]*?)-->)?/.exec(source);
      const comment = owners()[name] ? [null, owners()[name]] : head && (head[1] || head[2]) ? [null, head[1] || head[2]] : null;
      const linked = new Map();
      const add = (id, state, how) => {
        const claim = byId.get(id);
        if (!claim) return;
        const entry = linked.get(id) || {claim, states: new Set(), how: new Set()};
        if (state) entry.states.add(state);
        entry.how.add(how);
        linked.set(id, entry);
      };
      // The chart's own links, attributed to the state they are in.
      const stack = [];
      for (const match of source.matchAll(/<(\/?)(state|parallel|final)\b([^>]*?)(\/?)>|<h:a rel="specification" href="[^"#]*#([^"]+)"/g)) {
        if (match[5]) { add(match[5], stack[stack.length - 1], 'chart'); continue; }
        if (match[1]) stack.pop();
        else if (!match[4]) stack.push(attr(match[3], 'id'));
      }
      for (const claim of claims) for (const href of claim.implementation) {
        const [path, state] = href.replace(/^\.\.\//, '').split('#');
        if (path === 'charts/' + file) add(claim.id, state, 'assessment');
      }
      const implemented = [...linked.values()].map(entry => ({...entry, states: [...entry.states]})).sort((a, b) => a.claim.id.localeCompare(b.claim.id, 'en', {numeric: true}));
      const cases = new Map();
      for (const {claim} of implemented) for (const test of claim.tests) {
        const key = test.href;
        const entry = cases.get(key) || {...test, claims: []};
        entry.claims.push(claim.id);
        cases.set(key, entry);
      }
      const status = {green: 0, yellow: 0, grey: 0};
      for (const {claim} of implemented) status[claim.status] = (status[claim.status] || 0) + 1;
      return {name, file, bytes: Buffer.byteLength(source), lines: source.split('\n').length, states, summary: comment ? comment[1].replace(/\s+/g, ' ').trim() : '', implemented, cases: [...cases.values()], status, source};
    });
  });
}

// The README's "Actor ownership" table: chart -> what it owns.
function owners() {
  const file = join(project, 'README.md');
  return cached([file], () => Object.fromEntries([...readFileSync(file, 'utf8').matchAll(/^\| `([a-z0-9-]+)` \| ([^|]+) \|$/gm)].map(([, chart, text]) => [chart, text.trim()])));
}

// A scenario file: its scenarios (cases) and their checks.
export function scenario(file) {
  if (!/^[a-z0-9-]+\.xml$/.test(file)) return null;
  const path = join(project, 'scenarios', file);
  if (!existsSync(path)) return null;
  return cached([path], () => {
    const text = readFileSync(path, 'utf8');
    const root = /<t:[a-z-]+ [^>]*>/.exec(text.replace(/^<\?xml[^>]*\?>\s*/, ''))?.[0] || '';
    const cases = [...text.matchAll(/<t:scenario ([^>]*)>([\s\S]*?)<\/t:scenario>/g)].map(([, attributes, body]) => ({
      id: attr(' ' + attributes, 'xml:id') || attr(' ' + attributes, 'id'),
      profile: attr(' ' + attributes, 'profile'),
      description: [...body.matchAll(/<h:p>([\s\S]*?)<\/h:p>/g)].map(([, p]) => plain(p)).join(' '),
      checks: [...body.matchAll(/<t:check name="([^"]*)"/g)].map(([, name]) => decode(name)),
      raw: body,
    }));
    return {file, profile: attr(root, 'profile'), cases};
  });
}

// The test stages (test-stages.json) and the last result of each
// (evidence/stages.json, written by the test runner).
export function stages() {
  const list = join(project, 'test-stages.json'), results = join(project, 'evidence/stages.json');
  return cached([list, results], () => {
    const defined = JSON.parse(readFileSync(list, 'utf8')).map(([name, file, env]) => ({name, file, env: env || {}}));
    const last = existsSync(results) ? JSON.parse(readFileSync(results, 'utf8')).stages || {} : {};
    const rows = defined.map(stage => ({...stage, result: last[stage.name] || null}));
    const counts = {defined: rows.length, passed: 0, failed: 0, skipped: 0, missing: 0};
    for (const row of rows) {
      const status = row.result?.status;
      if (status === 'passed' || status === 'failed' || status === 'skipped') counts[status]++;
      else counts.missing++;
    }
    return {rows, counts};
  });
}

// The verifier's coverage: for every claim of the server and client roles,
// the chart states that check it, or why none can.
export function coverage() {
  const files = {server: join(project, 'work/verify-server-verify-coverage.xml'), client: join(project, 'work/verify-client-verify-coverage.xml')};
  return cached(Object.values(files), () => Object.fromEntries(Object.entries(files).filter(([, file]) => existsSync(file)).map(([kind, file]) => {
    const text = readFileSync(file, 'utf8');
    const claims = [...text.matchAll(/<v:claim ([^>]*?)(?:\/>|>([\s\S]*?)<\/v:claim>)/g)].map(([, attributes, body = '']) => ({
      id: attr(' ' + attributes, 'id'), status: attr(' ' + attributes, 'status'), applicability: attr(' ' + attributes, 'applicability'), roles: attr(' ' + attributes, 'roles'),
      states: [...body.matchAll(/<v:state ([^>]*)\/>/g)].map(([, s]) => ({chart: attr(' ' + s, 'chart'), state: attr(' ' + s, 'state')})),
      reason: plain(body.replace(/<v:state [^>]*\/>/g, '')),
    }));
    const counts = {};
    for (const claim of claims) counts[claim.status] = (counts[claim.status] || 0) + 1;
    return [kind, {file: file.slice(project.length + 1), claims, counts, total: claims.length}];
  })));
}

// The verifier's reports already made (build/verify/*.html).
export function reports() {
  const directory = join(project, 'build/verify');
  if (!existsSync(directory)) return [];
  return readdirSync(directory).filter(name => name.endsWith('.html')).sort().map(name => {
    const text = readFileSync(join(directory, name), 'utf8');
    const title = plain(/<title>([\s\S]*?)<\/title>/.exec(text)?.[1] || name);
    const summary = plain(/<p><strong>[\s\S]*?<\/p>/.exec(text)?.[0] || '');
    return {name: name.slice(0, -5), file: name, title, summary, pilot: name.startsWith('pilot-'), modified: statSync(join(directory, name)).mtime};
  });
}

// The pilot's findings (evidence/verify-pilot-*.xml): third-party production
// services observed without sign-in. Shown to the owner only.
export function pilots() {
  const directory = join(project, 'evidence');
  const files = readdirSync(directory).filter(name => /^verify-pilot-.*\.xml$/.test(name)).sort();
  return cached(files.map(name => join(directory, name)), () => files.map(name => {
    const text = readFileSync(join(directory, name), 'utf8');
    const root = /<t:results [^>]*>/.exec(text)?.[0] || '';
    const results = [...text.matchAll(/<t:result ([^>]*)>([\s\S]*?)<\/t:result>/g)].map(([, attributes, body]) => ({
      claim: attr(' ' + attributes, 'claim'), status: attr(' ' + attributes, 'status'), debatable: attr(' ' + attributes, 'debatable') === 'true',
      checks: [...body.matchAll(/<t:check ([^>]*)>([\s\S]*?)<\/t:check>/g)].map(([, a, observation]) => ({chart: attr(' ' + a, 'chart'), state: attr(' ' + a, 'state'), status: attr(' ' + a, 'status'), debatable: attr(' ' + a, 'debatable') === 'true', observation: decode(observation)})),
    }));
    const observations = [...text.matchAll(/<t:observation ([^>]*)>([\s\S]*?)<\/t:observation>/g)].map(([, a, body]) => ({topic: attr(' ' + a, 'topic'), status: attr(' ' + a, 'status'), chart: attr(' ' + a, 'chart'), state: attr(' ' + a, 'state'), text: decode(body)}));
    const requests = [...text.matchAll(/<t:requests ([^>]*)\/>/g)].map(([, a]) => ({host: attr(' ' + a, 'host'), sent: attr(' ' + a, 'sent'), budget: attr(' ' + a, 'budget')}));
    const paths = [...text.matchAll(/<t:path ([^>]*)>([\s\S]*?)<\/t:path>/g)].map(([, a, chain]) => ({host: attr(' ' + a, 'host'), intercepted: attr(' ' + a, 'intercepted') === 'true', chain: decode(chain)}));
    const names = ['target', 'roles', 'profile', 'started', 'finished', 'passed', 'failed', 'debatable', 'needs-sign-in', 'not-claimed', 'not-observable', 'unchecked', 'violations', 'requests', 'replayed', 'user-agent'];
    return {file: name, ...Object.fromEntries(names.map(key => [key, attr(root, key)])), results, observations, requestsByHost: requests, paths};
  }));
}

export function verifierCharts() {
  const directories = ['verify/charts', 'verify/pilot/charts'];
  return directories.flatMap(directory => existsSync(join(project, directory)) ? readdirSync(join(project, directory)).filter(name => name.endsWith('.scxml')).map(name => directory + '/' + name) : []);
}
