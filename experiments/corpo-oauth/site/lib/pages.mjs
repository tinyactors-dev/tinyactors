// The site's pages. Each says what it shows and how that is proven.
import {html, raw, page, pill, bar, number, source, escape} from './html.mjs';
import {ledger, claimCounts, charts, scenario, stages, coverage, reports, pilots} from './data.mjs';

const claimLink = id => `/claims/#claim=${encodeURIComponent(id)}`;
const scenarioLink = href => {
  const [path, fragment] = href.replace(/^\.\.\//, '').split('#');
  return path.startsWith('scenarios/') ? `/${path.replace(/\.xml$/, '')}/${fragment ? '#' + encodeURIComponent(fragment) : ''}` : null;
};
const percent = (part, whole) => whole ? Math.round(100 * part / whole) + '%' : '—';

export function home() {
  const {rows, total} = claimCounts();
  const {generated, fingerprint, integrityCurrent} = ledger();
  const list = charts();
  const states = list.reduce((sum, chart) => sum + chart.states.length, 0);
  const lines = list.reduce((sum, chart) => sum + chart.lines, 0);
  const stage = stages().counts;
  const cover = coverage();
  const server = cover.server || {counts: {}, total: 0}, client = cover.client || {counts: {}, total: 0};
  const checked = (server.counts.checked || 0) + (client.counts.checked || 0), coverTotal = server.total + client.total;
  return page({title: 'Home', path: '/', description: 'An OAuth 2.1 / OpenID provider and its clients written as SCXML statecharts, tied claim by claim to 23 specifications.', body: html`
<div class="eyebrow">Executable specification</div>
<h1>An OAuth 2.1 and OpenID provider, written as statecharts</h1>
<p class="lede">Every protocol decision of this authorization server, and of the clients that talk to it, is an SCXML chart running on tinyactors. Each normative paragraph of 23 specifications is a claim, and each claim links to the chart states that meet it and to the scenario cases that test them.</p>
<div class="proof"><p><strong>How it is proven.</strong> A claim is green only when its assessment was reviewed, its source text still hashes to what was reviewed, and the scenario cases linked to it passed under every runtime in a test run of the current source fingerprint. Yellow is a known gap or an unmet acceptance condition. Context paragraphs define terms and oblige nothing executable. Passing local tests is not a certification.</p></div>

<div class="tiles">
  <a class="panel tile" href="/claims/">
    <div class="tile-label">Claims green</div>
    <div class="tile-number">${number(total.green)} <small>of ${number(total.total)}</small></div>
    ${bar([['green', total.green], ['yellow', total.yellow], ['grey', total.grey]], total.total)}
    <div class="tile-note"><span class="dot yellow"></span>${number(total.yellow)} yellow · <span class="dot grey"></span>${number(total.grey)} context</div>
    <div class="tile-more">The claim matrix →</div>
  </a>
  <a class="panel tile" href="/charts/">
    <div class="tile-label">Charts</div>
    <div class="tile-number">${list.length}</div>
    <div class="tile-note">${number(states)} states in ${number(lines)} lines of SCXML: the provider's endpoints, its upstream login, and the OAuth, OpenID and MCP clients.</div>
    <div class="tile-more">Every chart, its claims and tests →</div>
  </a>
  <a class="panel tile" href="/stages/">
    <div class="tile-label">Test stages passed</div>
    <div class="tile-number">${stage.passed} <small>of ${stage.defined}</small></div>
    ${bar([['green', stage.passed], ['failed', stage.failed], ['yellow', stage.skipped], ['grey', stage.missing]], stage.defined)}
    <div class="tile-note">${stage.failed} failed, ${stage.skipped} skipped, ${stage.missing} without a result in the last recorded run.</div>
    <div class="tile-more">Each stage and its last result →</div>
  </a>
  <a class="panel tile" href="/verify/#coverage">
    <div class="tile-label">Verifier coverage</div>
    <div class="tile-number">${percent(checked, coverTotal)} <small>checked</small></div>
    ${bar([['green', checked], ['yellow', (server.counts['not-built'] || 0) + (client.counts['not-built'] || 0)], ['grey', (server.counts['not-observable'] || 0) + (client.counts['not-observable'] || 0)]], coverTotal)}
    <div class="tile-note">${number(checked)} of ${number(coverTotal)} claims of the server and client roles are checked from outside by a verifier chart; the rest are not observable or not built yet.</div>
    <div class="tile-more">The verifier →</div>
  </a>
</div>

<h2>Claims by specification</h2>
<p class="muted">Each row is one pinned specification, split into its normative paragraphs. Select a number to open the matrix.</p>
<div class="panel table-wrap"><table>
<thead><tr><th>Specification</th><th class="num">Green</th><th class="num">Yellow</th><th class="num">Context</th><th class="num">Total</th><th class="hide-narrow" style="width:22%">Share</th></tr></thead>
<tbody>${rows.map(row => html`<tr>
  <td><a class="spec-name" href="${row.spec.url}" rel="noreferrer">${row.spec.title}</a><div class="spec-id">${row.spec.id} · ${row.spec.role}</div></td>
  <td class="num"><a href="/claims/#view=claims">${row.green}</a></td>
  <td class="num"><a href="/claims/#view=claims">${row.yellow}</a></td>
  <td class="num"><a href="/claims/#view=claims">${row.grey}</a></td>
  <td class="num">${row.total}</td>
  <td class="hide-narrow">${bar([['green', row.green], ['yellow', row.yellow], ['grey', row.grey]], row.total)}</td>
</tr>`)}
<tr><td><strong>All specifications</strong></td><td class="num"><strong>${number(total.green)}</strong></td><td class="num"><strong>${total.yellow}</strong></td><td class="num"><strong>${total.grey}</strong></td><td class="num"><strong>${number(total.total)}</strong></td><td class="hide-narrow">${bar([['green', total.green], ['yellow', total.yellow], ['grey', total.grey]], total.total)}</td></tr>
</tbody></table></div>
<p class="small faint">Ledger generated ${generated}; source fingerprint <code>${fingerprint.slice(0, 16)}</code>; source integrity ${integrityCurrent ? 'current' : 'not current'}.</p>

<h2>What is here</h2>
<div class="cards">
  <a class="panel card" href="/lab/"><h3>The lab</h3><p>Scenarios played in your browser: browser tabs as clients, agents as MCP clients, an upstream provider. The same charts run on tinyactors compiled to WebAssembly.</p></a>
  <a class="panel card" href="/claims/"><h3>The claims dashboard</h3><p>Every normative paragraph of the 23 specifications, its status, the reasoning, the chart states and the scenario cases behind it.</p></a>
  <a class="panel card" href="/charts/"><h3>The charts</h3><p>Each chart's diagram and source, the claims it implements and the scenario cases that exercise it.</p></a>
  <a class="panel card" href="/verify/"><h3>The verifier</h3><p>Counterparty charts that judge a deployed server or client over real I/O. Its reports, its coverage, and a run against a server you name.</p></a>
  <a class="panel card" href="/provider/"><h3>A live provider</h3><p>The provider in its complete profile, with fixture sign-in, to point a test client at.</p></a>
</div>
`});
}

export function stagesPage() {
  const {rows, counts} = stages();
  return page({title: 'Test stages', path: '/stages/', body: html`
<div class="eyebrow">Tests</div>
<h1>Test stages</h1>
<p class="lede">The full suite (<code>npm test</code>) runs these ${counts.defined} stages in order (<code>test-stages.json</code>). Each row shows the result the test runner last recorded in <code>evidence/stages.json</code>.</p>
<div class="proof"><p><strong>How to read it.</strong> A stage is a test program; many run the same scenarios under three runtimes (the tinyactors CLI, the embedded host, and XState machines compiled from the charts). A result belongs to the source fingerprint it names: a pass for an older fingerprint is history, not current evidence. The claims dashboard counts a claim green only against the current fingerprint.</p></div>
<div class="stats"><span><strong>${counts.passed}</strong> passed</span><span><strong>${counts.failed}</strong> failed</span><span><strong>${counts.skipped}</strong> skipped</span><span><strong>${counts.missing}</strong> without a result</span></div>
<div class="filter"><input type="search" placeholder="Filter stages" data-filter=".stage-row" aria-label="Filter stages"><span class="muted small" id="filter-count"></span></div>
<div class="panel table-wrap"><table>
<thead><tr><th>#</th><th>Stage</th><th class="hide-narrow">Program</th><th>Last result</th><th class="num hide-narrow">Time</th><th class="hide-narrow">Finished</th></tr></thead>
<tbody>${rows.map((row, index) => html`<tr class="stage-row">
<td class="num faint">${index + 1}</td>
<td>${row.name}${Object.keys(row.env).length ? html`<div class="spec-id">${Object.entries(row.env).map(([k, v]) => k + '=' + v).join(' ')}</div>` : ''}</td>
<td class="hide-narrow"><code>${row.file}</code></td>
<td>${pill(row.result?.status || 'missing', row.result?.status || 'no result')}</td>
<td class="num hide-narrow">${row.result?.elapsedMs ? (row.result.elapsedMs / 1000).toFixed(1) + ' s' : ''}</td>
<td class="hide-narrow small muted">${row.result?.finished ? row.result.finished.replace('T', ' ').slice(0, 16) : ''}${row.result?.fingerprint && row.result.fingerprint !== ledger().fingerprint ? html` <span class="pill s-yellow" title="recorded for another source fingerprint">older source</span>` : ''}</td>
</tr>`)}</tbody></table></div>
`});
}

export function chartsPage() {
  const list = charts();
  return page({title: 'Charts', path: '/charts/', body: html`
<div class="eyebrow">Chart explorer</div>
<h1>The charts</h1>
<p class="lede">${list.length} SCXML charts in <code>charts/</code>: the provider's endpoints and stores, its login at an upstream provider, and the clients (a browser OAuth client, an OpenID relying party, an MCP client agent, a device). Each one runs unchanged on the embedded host, the CLI and the browser lab.</p>
<div class="proof"><p><strong>How it is proven.</strong> A chart implements a claim when one of its states links the claim's paragraph (<code>h:aside class="specification-links"</code>) or when the claim's reviewed assessment names the chart as its implementation. The scenario cases are those the claims link: their checks run against this chart in the test suite.</p></div>
<div class="filter"><input type="search" placeholder="Filter by name, description or claim" data-filter=".chart-card" aria-label="Filter charts"><span class="muted small" id="filter-count"></span></div>
<div class="cards">${list.map(chart => {
  const total = chart.implemented.length;
  return html`<a class="panel card chart-card" href="/charts/${chart.name}/" data-text="${(chart.name + ' ' + chart.summary + ' ' + chart.implemented.map(entry => entry.claim.id).join(' ')).toLowerCase()}">
<h3>${chart.name}</h3>
<p>${chart.summary || 'No description comment.'}</p>
${bar([['green', chart.status.green], ['yellow', chart.status.yellow], ['grey', chart.status.grey]], total)}
<div class="meta"><span>${chart.states.length} states</span><span>${total} claim${total === 1 ? '' : 's'}</span><span>${chart.cases.length} case${chart.cases.length === 1 ? '' : 's'}</span></div>
</a>`;
})}</div>
`});
}

export function chartPage(name) {
  const chart = charts().find(candidate => candidate.name === name);
  if (!chart) return null;
  const groups = {green: [], yellow: [], grey: []};
  for (const entry of chart.implemented) (groups[entry.claim.status] || (groups[entry.claim.status] = [])).push(entry);
  const byState = new Map();
  for (const entry of chart.implemented) for (const state of entry.states) (byState.get(state) || byState.set(state, []).get(state)).push(entry.claim);
  const casesByFile = new Map();
  for (const test of chart.cases) { const file = test.href.replace(/^\.\.\//, '').split('#')[0]; (casesByFile.get(file) || casesByFile.set(file, []).get(file)).push(test); }
  const claimItem = ({claim, states, how}) => html`<li>
<div class="claim-head">${pill(claim.status)} <a href="${claimLink(claim.id)}"><code>${claim.id}</code></a> <span class="muted small">${claim.heading}</span></div>
<div class="claim-text">${claim.text.length > 260 ? claim.text.slice(0, 257) + '…' : claim.text}</div>
<div class="state-tags">${states.map(state => html`<code>#${state}</code>`)}${how.has('chart') ? '' : html`<span class="faint small">linked by its assessment</span>`}</div>
</li>`;
  return page({title: chart.name, path: '/charts/', body: html`
<div class="eyebrow"><a href="/charts/">Charts</a> / ${chart.name}</div>
<div class="chart-head"><div><h1><code>${chart.name}</code></h1>
<p class="lede">${chart.summary || ''}</p></div>
<a class="btn" href="/charts/${chart.name}.scxml" download>Download the SCXML</a></div>
<div class="stats"><span><strong>${chart.states.length}</strong> states</span><span><strong>${chart.lines}</strong> lines</span><span><strong>${chart.implemented.length}</strong> claims implemented: <span class="dot green"></span>${chart.status.green || 0} <span class="dot yellow"></span>${chart.status.yellow || 0} <span class="dot grey"></span>${chart.status.grey || 0}</span><span><strong>${chart.cases.length}</strong> scenario cases</span></div>
<div class="proof"><p><strong>What you are looking at.</strong> The diagram is drawn by <code>tinyactors graph -f svg</code> from the chart itself; the claims are the paragraphs its states link and those whose reviewed assessment names it; the cases are the scenario cases those claims list, each run by the test suite. A claim's colour is the ledger's, for the whole claim, not just this chart's part of it.</p></div>
<section class="panel diagram" data-diagram>
<div class="diagram-tools"><span>Diagram</span><button class="btn" type="button" data-zoom="fit">Fit</button><button class="btn" type="button" data-zoom="out" aria-label="Zoom out">−</button><button class="btn" type="button" data-zoom="in" aria-label="Zoom in">+</button><button class="btn" type="button" data-zoom="one">100%</button><a class="btn" href="/charts/${chart.name}.svg">Open</a></div>
<div class="diagram-view"><img src="/charts/${chart.name}.svg" alt="State diagram of ${chart.name}" draggable="false"></div>
</section>
<div class="cols">
<section><h2>Claims it implements</h2>
${chart.implemented.length ? '' : html`<p class="muted">No claim links this chart. It is plumbing for other charts (a timer, a maintenance loop) and is tested through them.</p>`}
${['yellow', 'green', 'grey'].filter(status => groups[status]?.length).map(status => html`<h3>${pill(status)} ${groups[status].length}</h3><ul class="claim-list">${groups[status].map(claimItem)}</ul>`)}
</section>
<section><h2>Scenario cases</h2>
${chart.cases.length ? '' : html`<p class="muted">No scenario case is linked through its claims.</p>`}
${[...casesByFile].map(([file, tests]) => html`<h3><a href="/${file.replace(/\.xml$/, '')}/">${file}</a></h3><ul class="claim-list">${tests.map(test => html`<li><div class="claim-head">${pill(test.status || 'unknown', test.status || 'no result')} <a href="${scenarioLink(test.href) || '#'}"><code>${test.id}</code></a></div><div class="claim-text">profiles ${test.profiles || '—'} · for ${test.claims.length} claim${test.claims.length === 1 ? '' : 's'}</div></li>`)}</ul>`)}
<h2>States</h2>
<div class="table-wrap panel"><table><thead><tr><th>State</th><th>Claims linked</th></tr></thead><tbody>
${chart.states.map(state => html`<tr><td><code>${state.id}</code>${state.kind !== 'state' ? html` <span class="faint small">${state.kind}</span>` : ''}</td><td>${(byState.get(state.id) || []).map(claim => html`<a href="${claimLink(claim.id)}"><span class="dot ${claim.status}"></span><code>${claim.id}</code></a> `)}</td></tr>`)}
</tbody></table></div>
</section>
</div>
<h2>Source</h2>
<details open><summary>charts/${chart.file} (${number(chart.bytes)} bytes)</summary>${source(chart.source)}</details>
`});
}

export function scenarioPage(file) {
  const data = scenario(file);
  if (!data) return null;
  return page({title: file, path: '/charts/', body: html`
<div class="eyebrow">Scenarios / ${file}</div>
<h1><code>scenarios/${file}</code></h1>
<p class="lede">${data.cases.length} scenario cases. A case names the checks a test program must discharge; the program fails when a declared check is not made or an undeclared one is.</p>
<div class="proof"><p><strong>How it is proven.</strong> The test stage that owns this file runs each case and records which checks passed in <code>evidence/</code>; the claims that link a case turn green only when it passed for the current source.</p></div>
${data.cases.map(item => html`<section class="panel panel-pad" id="${item.id}" style="margin:14px 0">
<h3 style="margin-top:0"><code>${item.id}</code>${item.profile ? html` <span class="muted small">profile ${item.profile}</span>` : ''}</h3>
${item.description ? html`<p class="muted">${item.description}</p>` : ''}
<ul>${item.checks.map(check => html`<li>${check}</li>`)}</ul>
</section>`)}
`});
}

export function verifyPage({owner}) {
  const list = reports().filter(report => !report.pilot);
  const cover = coverage();
  const kinds = [['server', 'Server roles', 'authorization server, OpenID provider, resource server'], ['client', 'Client roles', 'OAuth client, relying party, MCP client, native app, client metadata publisher']];
  return page({title: 'Verifier', path: '/verify/', body: html`
<div class="eyebrow">Verifier</div>
<h1>The verifier: charts that judge a deployment</h1>
<p class="lede">Every claim is a promise a running deployment keeps or breaks. The verifier plays the counterparty as charts: client-side charts drive a deployed server, provider-side charts a deployed client, over real HTTPS, TLS and DNS, and give a verdict per claim: passed, failed, not claimed by the target, or not observable from outside.</p>
<div class="proof"><p><strong>How it is proven.</strong> The verifier never imports the provider: the target is a black box behind its network and its bindings. It is proven by passing this project's own deployments (strict, dynamic and complete profiles behind real TLS), by failing deliberately broken ones (mutants: a TLS terminator that accepts TLS 1.0, a reused code accepted, a client that skips state or PKCE, …), and by running against independent implementations (<code>oidc-provider</code>, an <code>oauth4webapi</code> client). The verifier does not make a claim green by itself.</p></div>
<div class="cards" style="margin-top:18px">
<a class="panel card" href="/verify/run/"><h3>Run it against a server</h3><p>Name a server's URL (or describe GitHub's endpoints); the verifier fetches what it advertises, writes a descriptor, and checks it politely without signing in.</p></a>
<a class="panel card" href="/verify/pilot/"><h3>The pilot's findings</h3><p>Amp's MCP server and Claude's client metadata document, observed in production without sign-in. ${owner ? '' : 'Owner only.'}</p></a>
<a class="panel card" href="#coverage"><h3>Coverage</h3><p>Which claims a counterparty can check, and why the others cannot be seen from outside.</p></a>
</div>
<h2>Reports</h2>
<p class="muted">The verifier's reports on this project's deployments, the independent implementations and the mutants (<code>build/verify/*.html</code>, made by the verifier tests).</p>
${list.length ? '' : html`<p class="proof warning">No report yet: run <code>node verify-server-test.mjs</code> and <code>node verify-client-test.mjs</code> on the VM.</p>`}
<div class="panel table-wrap"><table><thead><tr><th>Target</th><th>Summary</th></tr></thead><tbody>
${list.map(report => html`<tr><td><a href="/verify/reports/${report.name}.html"><code>${report.name}</code></a></td><td class="small muted">${report.summary}</td></tr>`)}
</tbody></table></div>
<h2 id="coverage">Coverage</h2>
<p class="muted">For every claim of a role: the verifier chart states that check it, or the reason none can. Written by the verifier streams to <code>work/verify-*-coverage.xml</code>.</p>
<div class="tiles">${kinds.filter(([kind]) => cover[kind]).map(([kind, label, roles]) => {
  const c = cover[kind];
  return html`<a class="panel tile" href="/verify/coverage/${kind}/"><div class="tile-label">${label}</div><div class="tile-number">${c.counts.checked || 0} <small>of ${c.total} checked</small></div>${bar([['green', c.counts.checked || 0], ['yellow', c.counts['not-built'] || 0], ['grey', c.counts['not-observable'] || 0]], c.total)}<div class="tile-note">${roles}. <span class="dot yellow"></span>${c.counts['not-built'] || 0} not built · <span class="dot grey"></span>${c.counts['not-observable'] || 0} not observable</div><div class="tile-more">Claim by claim →</div></a>`;
})}</div>
`});
}

export function coveragePage(kind) {
  const c = coverage()[kind];
  if (!c) return null;
  const order = ['not-built', 'not-observable', 'checked'];
  const rows = [...c.claims].sort((a, b) => order.indexOf(a.status) - order.indexOf(b.status) || a.id.localeCompare(b.id, 'en', {numeric: true}));
  const {byId} = ledger();
  return page({title: `Coverage: ${kind}`, path: '/verify/', body: html`
<div class="eyebrow"><a href="/verify/">Verifier</a> / coverage</div>
<h1>Coverage of the ${kind} roles</h1>
<p class="lede">${c.total} claims. ${c.counts.checked || 0} are checked by a verifier chart state, ${c.counts['not-observable'] || 0} cannot be seen by any counterparty, ${c.counts['not-built'] || 0} could be and are not checked yet.</p>
<div class="proof"><p><strong>Source.</strong> <code>${c.file}</code>, generated from the verifier charts' specification links and the reviewed reasons in <code>verify/coverage/</code>. A claim a chart links counts as checked, whatever a review says.</p></div>
<div class="filter"><input type="search" placeholder="Filter by claim, chart or reason" data-filter=".cover-row" data-select="#cover-kind" aria-label="Filter claims"><select id="cover-kind" aria-label="Status"><option value="">Every status</option>${order.map(status => html`<option value="${status}">${status}</option>`)}</select><span class="muted small" id="filter-count"></span></div>
<div class="panel table-wrap"><table><thead><tr><th>Claim</th><th>Status</th><th>Checked by, or why not</th></tr></thead><tbody>
${rows.map(claim => html`<tr class="cover-row" data-kind="${claim.status}"><td><a href="${claimLink(claim.id)}"><code>${claim.id}</code></a><div class="spec-id">${claim.applicability || claim.roles}</div>${byId.get(claim.id) ? html`<div class="small muted">${byId.get(claim.id).heading}</div>` : ''}</td><td>${pill(claim.status)}</td><td class="small">${claim.states.length ? claim.states.map(state => html`<code>${state.chart}#${state.state}</code> `) : ''}${claim.reason ? html`<span class="muted">${claim.reason}</span>` : ''}</td></tr>`)}
</tbody></table></div>
`});
}

export function pilotPage() {
  const list = pilots();
  const {byId} = ledger();
  return page({title: 'Pilot findings', path: '/verify/', body: html`
<div class="eyebrow"><a href="/verify/">Verifier</a> / pilot · owner only</div>
<h1>The pilot: two production services, observed without sign-in</h1>
<p class="lede">Phase A of <code>verify/pilot/PHASES.md</code>: the verifier pointed at Amp's MCP server and its authorization server, and at Claude's client metadata document, sending only invalid input or public documents, one request a second, within a budget, following no redirect.</p>
<div class="proof warning"><p><strong>Private.</strong> These are observations of other organisations' production services. They are shown only to this site's owner and are not to be published as findings without review: a verdict marked debatable could be reversed by a reasonable reading of the specification, and the run saw nothing past sign-in.</p></div>
${list.map(pilot => {
  const failed = pilot.results.filter(result => result.status === 'failed');
  const notable = pilot.observations.filter(observation => observation.status !== 'consistent');
  return html`<section class="panel panel-pad" style="margin:18px 0">
<h2 style="margin-top:0"><code>${pilot.target}</code></h2>
<dl class="kv"><dt>Roles</dt><dd>${pilot.roles}</dd><dt>Profile</dt><dd>${pilot.profile}</dd><dt>Run</dt><dd>${pilot.started} to ${pilot.finished}${pilot.replayed === 'true' ? ' (re-judged from the recording)' : ''}</dd>
<dt>Requests</dt><dd>${pilot.requestsByHost.map(entry => `${entry.host}: ${entry.sent} of ${entry.budget}`).join('; ') || pilot.requests}</dd>
<dt>Network path</dt><dd>${pilot.paths.map(path => `${path.host}: ${path.intercepted ? 'intercepted' : 'public root'}`).join('; ')}</dd>
<dt>Verdicts</dt><dd>${pill('passed', pilot.passed + ' passed')} ${pill('failed', pilot.failed + ' failed')} ${pill('debatable', pilot.debatable + ' debatable')} ${pill('needs-sign-in', pilot['needs-sign-in'] + ' need sign-in')} ${pill('not-observable', pilot['not-observable'] + ' not observable')} ${pill('not-claimed', pilot['not-claimed'] + ' not claimed')}; ${pilot.unchecked} unchecked</dd></dl>
<h3>Failed</h3>
${failed.length ? html`<ul class="claim-list">${failed.map(result => html`<li><div class="claim-head">${pill('failed')}${result.debatable ? pill('debatable') : ''} <a href="${claimLink(result.claim)}"><code>${result.claim}</code></a> <span class="muted small">${byId.get(result.claim)?.heading || ''}</span></div>${result.checks.filter(check => check.status === 'failed').map(check => html`<div class="claim-text"><code>${check.chart}#${check.state}</code>: ${check.observation}</div>`)}</li>`)}</ul>` : html`<p class="muted">None.</p>`}
<h3>Observations beyond the claim registry</h3>
${notable.length ? html`<ul class="claim-list">${notable.map(observation => html`<li><div class="claim-head">${pill(observation.status === 'note' ? 'not-observable' : observation.status === 'debatable' ? 'debatable' : observation.status === 'inconsistent' || observation.status === 'failed' ? 'failed' : 'not-observable', observation.status)} <strong>${observation.topic}</strong></div><div class="claim-text">${observation.text}</div></li>`)}</ul>` : html`<p class="muted">None.</p>`}
<details><summary>Every verdict (${pilot.results.length})</summary><div class="table-wrap"><table><thead><tr><th>Claim</th><th>Verdict</th><th>Observation</th></tr></thead><tbody>
${pilot.results.map(result => html`<tr><td><a href="${claimLink(result.claim)}"><code>${result.claim}</code></a></td><td>${pill(result.status)}${result.debatable ? pill('debatable') : ''}</td><td class="small muted">${result.checks.map(check => check.observation).filter(Boolean).join(' · ')}</td></tr>`)}
</tbody></table></div></details>
</section>`;
})}
`});
}

export function runFormPage({runs, running, budget}) {
  return page({title: 'Run the verifier', path: '/verify/', scripts: ['/static/verify.js'], body: html`
<div class="eyebrow"><a href="/verify/">Verifier</a> / run · owner only</div>
<h1>Check a server without signing in</h1>
<p class="lede">The verifier fetches the server's discovery metadata, writes a target descriptor that declares only what the server advertises, and runs phase A: transport and TLS, discovery documents, a protected resource's challenges, authorization requests that should be refused, and the token, revocation and introspection endpoints with invalid input.</p>
<div class="proof"><p><strong>How it behaves.</strong> Every request goes through the pilot's polite network: a generic User-Agent, at most one request a second per host, only the target's own hosts, at most ${budget} requests in the whole run, and a full stop at a 429, a 503 with Retry-After or a page that asks automated clients to stop. It sends no credentials, follows no redirect and completes no flow. One run at a time.</p></div>
${running ? html`<p class="proof warning">A run is in progress: <a href="/verify/runs/${running}/">follow it</a>. A new run can start when it ends.</p>` : ''}
<form id="run-form" class="panel panel-pad form" novalidate>
<input type="hidden" name="mode" value="discovery">
<div class="tabs" role="tablist"><button type="button" role="tab" data-mode="discovery" aria-selected="true">From its metadata</button><button type="button" role="tab" data-mode="manual" aria-selected="false">From its endpoints</button></div>
<div data-panel="discovery" class="form">
<div class="field"><label for="url">Server, resource or issuer URL</label><input id="url" name="url" type="url" placeholder="https://ampcode.com/mcp" data-required><span class="hint">An MCP server's URL (its protected resource metadata names the authorization server) or an issuer (https://accounts.example.com).</span></div>
</div>
<div data-panel="manual" class="form" hidden>
<p class="muted small" style="margin:0">For a server that publishes no authorization server metadata. <button class="btn" type="button" data-fill="github">Fill in GitHub</button></p>
<div class="field"><label for="issuer">Issuer (its origin)</label><input id="issuer" name="issuer" type="url" placeholder="https://github.com" data-required></div>
<div class="field"><label for="authorizationEndpoint">Authorization endpoint</label><input id="authorizationEndpoint" name="authorizationEndpoint" type="url" placeholder="https://github.com/login/oauth/authorize" data-required></div>
<div class="field"><label for="tokenEndpoint">Token endpoint</label><input id="tokenEndpoint" name="tokenEndpoint" type="url" placeholder="https://github.com/login/oauth/access_token" data-required></div>
<div class="field"><label for="revocationEndpoint">Revocation endpoint (optional)</label><input id="revocationEndpoint" name="revocationEndpoint" type="url"></div>
</div>
<details><summary>The client the requests name</summary>
<p class="muted small">Authorization requests name a public client. By default it is Claude's client metadata document, which a server that supports client ID metadata documents can fetch; a server without that support refuses it as unknown. For a server like GitHub, enter the client ID of an OAuth app you registered there and its callback URL.</p>
<div class="field"><label for="clientId">Client ID</label><input id="clientId" name="clientId" type="text" placeholder="https://claude.ai/oauth/mcp-oauth-client-metadata"></div>
<div class="field"><label for="redirectURI">Redirect URI</label><input id="redirectURI" name="redirectURI" type="url" placeholder="https://claude.ai/api/mcp/auth_callback"></div>
</details>
<label class="check"><input type="checkbox" name="confirm" required><span>I may test this host: it is mine, or its operator allows this kind of unauthenticated, rate-limited protocol check.</span></label>
<div><button class="btn primary" type="submit"${running ? ' disabled' : ''}>Run the verifier</button> <span id="run-status" class="muted small" role="status"></span></div>
</form>
<h2>Earlier runs</h2>
${runs.length ? html`<div class="panel table-wrap"><table><thead><tr><th>Started</th><th>Target</th><th>Result</th></tr></thead><tbody>${runs.map(run => html`<tr><td class="small"><a href="/verify/runs/${run.id}/">${run.started.replace('T', ' ').slice(0, 19)}</a></td><td><code>${run.target}</code></td><td class="small">${run.state === 'finished' ? Object.entries(run.counts || {}).map(([k, v]) => pill(k, v + ' ' + k)) : pill(run.state === 'running' ? 'skipped' : 'failed', run.state)}</td></tr>`)}</tbody></table></div>` : html`<p class="muted">None yet.</p>`}
`});
}

export function runPage(run, budget) {
  return page({title: 'Verifier run', path: '/verify/', scripts: ['/static/verify.js'], body: html`
<div class="eyebrow"><a href="/verify/">Verifier</a> / <a href="/verify/run/">run</a> / ${run.id}</div>
<h1>Run against <code>${run.target}</code></h1>
<div id="run-progress" data-run="${run.id}" data-budget="${budget}">
<div class="progress-line"><span id="run-state" class="pill s-skipped">Running</span><div class="bar"><span id="run-bar" class="green" style="width:0%"></span></div><span id="run-count" class="small muted">0 requests</span></div>
<section id="run-result" class="proof" hidden><p><strong>Verdicts:</strong> <span data-summary></span></p><p><a class="btn primary" href="/verify/runs/${run.id}/report">Open the report</a> <a class="btn" href="/verify/runs/${run.id}/target.xml">The descriptor</a> <a class="btn" href="/verify/runs/${run.id}/evidence.xml">The evidence</a></p></section>
<h2>Progress</h2>
<div id="run-log" class="log" aria-live="polite"></div>
</div>
<p class="small muted">The request log keeps method, URL and status only: no bodies, no request headers. Query values that could be codes or tokens are redacted.</p>
`});
}

export function providerPage({metadata, origin, error}) {
  return page({title: 'Live provider', path: '/provider/', body: html`
<div class="eyebrow">Live provider</div>
<h1>The provider, running</h1>
<p class="lede"><code>server.mjs</code> in its <code>complete</code> profile (every optional feature of <code>authorization-profiles.xml</code> on) at <a href="${origin}/.well-known/openid-configuration"><code>${origin}</code></a>, with its keys and records on this VM.</p>
<div class="proof warning"><p><strong>A test deployment, with fixture sign-in.</strong> There are no real accounts. The sign-in page lets anyone who reaches it continue as a test user (Alice or Bob) without a password, and the provider then asks for consent as it would after a real sign-in. Use it to try a client against a real HTTPS provider; do not use it for anything real, and expect its data to be wiped.</p></div>
<div class="proof"><p><strong>How it is proven.</strong> This is the code the test suite runs and the verifier passes: <code>verify-server-complete-test.mjs</code> runs the verifier against the same profile behind real TLS and requires every judged claim to pass. Here exe.dev terminates TLS in front of it; the issuer is fixed configuration, never read from a forwarded header.</p></div>
<h2>Point a client at it</h2>
<ol class="steps">
<li>Discovery: <code>${origin}/.well-known/oauth-authorization-server</code> or <code>${origin}/.well-known/openid-configuration</code>; the MCP resource is <code>${origin}/mcp</code>, its metadata at <code>${origin}/.well-known/oauth-protected-resource/mcp</code>.</li>
<li>Register a client: <code>POST ${origin}/register</code> with JSON metadata (dynamic registration), or use a client ID metadata document URL as <code>client_id</code>.</li>
<li>Send the user to the authorization endpoint with PKCE (S256), <code>state</code> and <code>resource=${origin}/mcp</code>. Choose a test user on the fixture sign-in page, then allow access on the consent page.</li>
<li>Redeem the code at <code>${origin}/token</code> with the code verifier; call <code>${origin}/mcp</code> or <code>${origin}/userinfo</code> with the access token.</li>
</ol>
<p class="muted">The site is private: exe.dev lets only the VM's owner through, so a client outside your browser (a command-line tool, a hosted agent) gets exe.dev's 401 before it reaches the provider. A browser client you run while signed in to exe.dev works.</p>
<h2>Its metadata</h2>
${error ? html`<p class="proof danger">The provider did not answer: ${error}. On the VM: <code>sudo systemctl status oauth-lab-provider</code>.</p>` : html`<pre class="json">${JSON.stringify(metadata, null, 2)}</pre>`}
`});
}

export function aboutPage() {
  return page({title: 'About this site', path: '/about/', body: html`
<div class="eyebrow">About</div>
<h1>How this site is built</h1>
<p class="lede">One Node server with no framework and no build step (<code>site/server.mjs</code>), reading the project's own files on each request (cached by modification time), on an exe.dev VM.</p>
<dl class="kv">
<dt>Home, Tests</dt><dd><code>inspector/data/progress.xml</code> (from <code>build-progress.py</code>), <code>test-stages.json</code>, <code>evidence/stages.json</code></dd>
<dt>Lab</dt><dd><code>build/site-lab/</code>, staged by <code>site/stage-lab.mjs</code> (as <code>scripts/stage-lab.py</code> does, with the sources added by a script instead of inline); tinyactors in WebAssembly runs in your browser</dd>
<dt>Claims</dt><dd><code>build/dashboard/</code>, staged by <code>scripts/stage-dashboard.py</code>; without the artifact database its live layer is absent</dd>
<dt>Charts</dt><dd><code>charts/*.scxml</code>, diagrams from <code>tinyactors graph -f svg --theme auto</code></dd>
<dt>Verifier</dt><dd><code>build/verify/*.html</code>, <code>work/verify-*-coverage.xml</code>, <code>evidence/verify-pilot-*.xml</code>; runs by <code>site/verifier/run-target.mjs</code></dd>
<dt>Provider</dt><dd><code>site/provider.mjs</code>, a separate service</dd>
</dl>
<p class="muted" style="margin-top:16px">Setup and restart: <code>site/SETUP.md</code>.</p>
`});
}

export function notFound(path) {
  return page({title: 'Not found', path, body: html`<h1>Not found</h1><p class="muted">Nothing at <code>${path}</code>. <a href="/">Home</a></p>`});
}

export function forbidden(path) {
  return page({title: 'Owner only', path, body: html`<h1>Owner only</h1><p class="muted">This page is shown only to the VM's owner, signed in through exe.dev.</p>`});
}

export {escape};
