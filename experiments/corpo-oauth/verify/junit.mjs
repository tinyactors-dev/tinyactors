// A verifier report as JUnit XML, for CI: one test suite per target, one test
// case per claim judged (its class the chart that judged it), failed claims as
// failures, not-claimed and not-observable ones as skipped with the reason, and
// each contract violation as an error of a case of its own. Claims of the
// target's roles that no chart checked are not cases: they are counted in the
// suite's properties, so a dashboard never shows them as passed.
const escape = text => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;')
  // XML 1.0 has no place for most control characters.
  .replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f]/g, '');

export function junit(report) {
  const name = report.target.name;
  const claims = Object.keys(report.verdicts).sort();
  const cases = [];
  let failures = 0, skipped = 0;
  for (const claim of claims) {
    const status = report.verdicts[claim];
    const entries = report.entries.filter(entry => entry.claim === claim);
    const chart = entries[0]?.chart || 'verifier';
    const text = entries.map(entry => `${entry.chart}#${entry.state} ${entry.status}: ${entry.observation}`).join('\n');
    let body = '';
    if (status === 'failed') {
      failures++;
      const failed = entries.filter(entry => entry.status === 'failed');
      body = `<failure message="${escape(failed.map(entry => entry.observation).join(' | ').slice(0, 500))}" type="failed">${escape(text)}</failure>`;
    } else if (status !== 'passed') {
      skipped++;
      body = `<skipped message="${escape(status + ': ' + entries.map(entry => entry.observation).join(' | ').slice(0, 500))}"/>`;
    }
    cases.push(`    <testcase classname="${escape(name + '.' + chart)}" name="${escape(claim)}">${body}${status === 'passed' ? `<system-out>${escape(text)}</system-out>` : ''}</testcase>`);
  }
  for (const [index, violation] of report.violations.entries()) {
    cases.push(`    <testcase classname="${escape(name + '.contract')}" name="violation ${index + 1}: ${escape([violation.processor || violation.chart || '', violation.event || '', violation.direction].filter(Boolean).join(' '))}"><error message="${escape(violation.problems.join('; ').slice(0, 500))}" type="contract-violation">${escape(violation.problems.join('\n'))}</error></testcase>`);
  }
  const errors = report.violations.length;
  const seconds = report.started && report.finished ? ((Date.parse(report.finished) - Date.parse(report.started)) / 1000).toFixed(3) : '0';
  return `<?xml version="1.0" encoding="UTF-8"?>
<testsuites name="oauth-verify" tests="${cases.length}" failures="${failures}" errors="${errors}" skipped="${skipped}" time="${seconds}">
  <testsuite name="${escape(name)}" tests="${cases.length}" failures="${failures}" errors="${errors}" skipped="${skipped}" time="${seconds}"${report.started ? ` timestamp="${escape(report.started)}"` : ''}>
    <properties>
      <property name="roles" value="${escape(report.target.roles.join(' '))}"/>
      <property name="unchecked" value="${(report.unchecked || []).length}"/>
    </properties>
${cases.join('\n')}
  </testsuite>
</testsuites>
`;
}
