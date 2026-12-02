// Processor contracts as XSD 1.1 (docs/CONTRACTS.md), checked with sxml in
// process (@tinyactors/sxml). A message is validated as the fn:json-to-xml
// form of {type, event, data} against the named type its processor and event
// select; a browser input as {event, data}; a definition (the provider's
// configuration, a token request) as the object itself. The verifier's own
// contracts are verify/contracts/processors.xsd; the provider's are
// contracts/messages.xsd, which the provider's tests check with this module
// too. Every schema is compiled once per process.
import {load} from '@tinyactors/sxml';
import {readFileSync} from 'node:fs';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {resolve} from 'node:path';

const FN = 'http://www.w3.org/2005/xpath-functions';
const sxml = await load();
// Schema documents (a contract file and the json.xsd it includes) are read from disk.
const processor = sxml.createProcessor({
  resolver: ({kind, absoluteUri}) => kind === 'schema-document' && absoluteUri.startsWith('file:') ? readFileSync(fileURLToPath(absoluteUri), 'utf8') : null,
});
const toXML = processor.compile('json-to-xml($json)', {variables: ['json']});
// The selection table every contract file carries in its annotations.
const table = processor.compile(`
  map {
    'processors': array { //xs:annotation/xs:appinfo/c:processor ! map { 'name': string(@name), 'uri': string(@uri), 'kind': string(@kind) } },
    'messages': array { //xs:complexType[xs:annotation/xs:appinfo/c:message] ! (let $m := xs:annotation/xs:appinfo/c:message return
      map { 'id': string(@name), 'processor': string($m/@processor), 'event': string($m/@event), 'direction': string($m/@direction) }) },
    'inputs': array { //xs:complexType[xs:annotation/xs:appinfo/c:input] ! map { 'id': string(@name), 'event': string(xs:annotation/xs:appinfo/c:input/@event) } },
    'definitions': array { //xs:complexType[xs:annotation/xs:appinfo/c:definition] ! string(@name) }
  }`, {namespaces: {xs: 'http://www.w3.org/2001/XMLSchema', c: 'urn:corpo:contracts'}});

const compiled = new Map();

/** The contracts of these XSD files (paths), compiled together once per
    process: {processors: [{name, uri, kind}], messages: [{id, processor,
    event, direction, schema}], inputs: [{id, event, schema}], definitions:
    {name: schema}}. A schema is what validate() takes. */
export function compileContracts(files) {
  const paths = files.map(file => resolve(file));
  const key = paths.join('\n');
  if (compiled.has(key)) return compiled.get(key);
  const schema = processor.compileSchema(paths.map(path => ({uri: pathToFileURL(path).href})));
  const contracts = {processors: [], messages: [], inputs: [], definitions: {}};
  const handle = id => ({id, type: `Q{${FN}}${id}`, compiled: schema});
  for (const path of paths) {
    const found = JSON.parse(table.evaluate({context: processor.parse(readFileSync(path, 'utf8'), {uri: pathToFileURL(path).href})}).serialize({method: 'json'}));
    contracts.processors.push(...found.processors.filter(p => !contracts.processors.some(known => known.uri === p.uri)));
    for (const message of found.messages) contracts.messages.push({...message, schema: handle(message.id)});
    for (const input of found.inputs) contracts.inputs.push({...input, schema: handle(input.id)});
    for (const name of found.definitions) contracts.definitions[name] = handle(name);
  }
  compiled.set(key, contracts);
  return contracts;
}

/** The violations of value against a schema of compileContracts (empty when
    valid), each as sxml reports it: the XSD constraint and its description. */
export function validate(schema, value) {
  let json;
  try { json = JSON.stringify(value); } catch (error) { return [`$: not JSON: ${error.message}`]; }
  if (json === undefined) return ['$: not JSON'];
  // The XML and the validated copy live in sxml's memory until disposed: a
  // process validates many thousands of messages.
  const document = toXML.evaluate({variables: {json}});
  try {
    const result = schema.compiled.validate(document, {type: schema.type});
    result.document?.dispose();
    return result.validity === 'valid' ? [] : result.reports.map(report => `${report.code}: ${report.description}`);
  } finally {
    document.dispose();
  }
}

/** The schema of one message, by processor URI, event and direction. */
export function messageSchema(contracts, processorURI, event, directions) {
  return contracts.messages.find(message => message.processor === processorURI && message.event === event && (!directions || directions.includes(message.direction)));
}

/** Throws unless {type, event, data} is a declared message of its processor. */
export function checkMessage(contracts, type, event, data) {
  const message = messageSchema(contracts, type, event);
  if (!message) throw Error(`Undeclared ${type} message ${event}`);
  const errors = validate(message.schema, {type, event, data});
  if (errors.length) throw Error(`${type} ${event}: ${errors.join('; ')}`);
}

/** The schema of a browser input, by its event (undefined for none). */
export function inputSchema(contracts, event) {
  return contracts.inputs.find(input => input.event === event)?.schema;
}

const here = fileURLToPath(new URL('.', import.meta.url));

/** The verifier's contracts (contracts/processors.xsd), with any further
    contract files in its format. */
export function loadContracts(files = []) {
  return compileContracts([resolve(here, 'contracts/processors.xsd'), ...files]);
}
