// XML through sxml (@tinyactors/sxml, in-process WebAssembly): a document
// checked against a schema, then read as plain data by one XQuery, so the
// loader never walks XML by hand.

import { readFileSync } from 'node:fs';
import { load } from '@tinyactors/sxml';

let processor;
async function sxml() {
  processor ??= (await load()).createProcessor();
  return processor;
}

// Every element as { name, ns, attributes: { '{ns}local' or 'local': text }, children },
// in document order.
const TREE = `
declare function local:element($e as element()) as map(*) {
  map {
    'name': local-name($e),
    'ns': namespace-uri($e),
    'attributes': map:merge(for $a in $e/@* return map:entry(
      if (namespace-uri($a) = '') then local-name($a) else '{' || namespace-uri($a) || '}' || local-name($a),
      string($a))),
    'children': array { for $c in $e/* return local:element($c) }
  }
};
local:element(/*)`;

// The document's tree, after checking it against `schema` (XSD text). A
// document that is not valid throws, every problem with its line.
export async function readValid(path, schema) {
  const p = await sxml();
  const text = readFileSync(path, 'utf8');
  const report = p.compileSchema(schema).validate(text, { uri: path });
  if (report.validity !== 'valid') {
    const problems = report.reports.map((r) => `${path}:${r.lineNumber}:${r.columnNumber}: ${r.description} (${r.code})`);
    throw new Error(`the world file is not valid:\n${problems.join('\n')}`);
  }
  return JSON.parse(p.compileQuery(TREE).evaluate({ context: report.document }).serialize({ method: 'json' }));
}

// The value of `<scxml name>` of a chart's text, or undefined.
export async function chartName(text) {
  const p = await sxml();
  const name = p.evaluate('/*/@name/string()', { context: p.parse(text) }).serialize({ method: 'json' });
  return name ? JSON.parse(name) : undefined;
}

// The local name of a document's root element.
export async function rootName(text) {
  const p = await sxml();
  return JSON.parse(p.evaluate('local-name(/*)', { context: p.parse(text) }).serialize({ method: 'json' }));
}

// A scripted driver with only timers and inputs has nothing to hand over.
export async function invokesChooser(text) {
  const p = await sxml();
  const test = 'exists(//*:invoke[@type="verify:chooser"])';
  return JSON.parse(p.evaluate(test, { context: p.parse(text) }).serialize({ method: 'json' }));
}
