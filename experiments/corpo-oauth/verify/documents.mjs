// The verifier's XML documents, read at run time: the claims each chart's
// states link (charts/*.scxml) and a target descriptor (schemas/target.xsd),
// with sxml in process (@tinyactors/sxml: sxml compiled to WebAssembly, XSD 1.1
// validation and XQuery 4.0; docs/PLAN.md, decisions 11 and 17). Each is one
// function here. The processor contracts (XSD, contracts/processors.xsd) are
// verify/contract.mjs's (loadContracts).
import {existsSync, readFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {load} from '@tinyactors/sxml';

const here = fileURLToPath(new URL('.', import.meta.url));

// One processor for the run; a document a query or schema names is read from
// the file system by its file: URI, and nothing else is.
const sxml = await load();
const processor = sxml.createProcessor({
  resolver: ({absoluteUri}) => {
    if (!absoluteUri?.startsWith('file:')) return undefined;
    try { return readFileSync(fileURLToPath(absoluteUri)); } catch { return undefined; }
  },
});
const queries = new Map();
let targetSchema = null;

function parse(file) {
  return processor.parse(readFileSync(file), {uri: pathToFileURL(file).href});
}

function xquery(context, queryFile) {
  if (!queries.has(queryFile)) queries.set(queryFile, processor.compileQuery(readFileSync(queryFile, 'utf8'), {baseUri: pathToFileURL(queryFile).href}));
  return JSON.parse(queries.get(queryFile).evaluate({context}).serialize({method: 'json'}));
}

/** The claims a verifier chart checks, by state: {name, states: [{id, claims, note}]}. */
export function readChartClaims(file) {
  return xquery(parse(file), join(here, 'schemas/chart-claims-json.xq'));
}

/** A target descriptor, validated against schemas/target.xsd, as JSON. Throws
    with sxml's message when it is not valid. */
export function readDescriptor(file) {
  const path = resolve(file);
  if (!existsSync(path)) throw Error('no target descriptor at ' + path);
  const schemaFile = join(here, 'schemas/target.xsd');
  targetSchema ??= processor.compileSchema([{text: readFileSync(schemaFile, 'utf8'), uri: pathToFileURL(schemaFile).href}]);
  const result = targetSchema.validate(readFileSync(path), {uri: pathToFileURL(path).href});
  if (result.validity !== 'valid') {
    throw Error(`${path} is not a target descriptor (verify/schemas/target.xsd): ` + result.reports.map(report => `${report.lineNumber}:${report.columnNumber} ${report.description || report.code}`).join('; '));
  }
  return xquery(result.document, join(here, 'schemas/target-json.xq'));
}

/** What evidence is stamped with: the tool and its version (package.json), and
    the fingerprint of the sources a caller verified, when it gives one
    (OAUTH_VERIFY_FINGERPRINT: this project's tests set it to its source
    fingerprint, which its evidence ledger compares). As XML attributes. */
export function toolVersion() {
  return 'oauth-verify/' + JSON.parse(readFileSync(join(here, 'package.json'), 'utf8')).version;
}
export function evidenceStamp() {
  const fingerprint = process.env.OAUTH_VERIFY_FINGERPRINT;
  return `verifier="${toolVersion()}"` + (fingerprint && /^[0-9a-f]+$/.test(fingerprint) ? ` fingerprint="${fingerprint}"` : '');
}
