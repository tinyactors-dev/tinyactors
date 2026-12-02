// Equivalence of the old contracts (JSON Schema, contracts/messages.xml and
// verify/contracts/processors.xml) and the new ones (XSD 1.1, checked with
// sxml): every recorded I/O record, every fixture of the tests, a generated
// instance of every contract, and mutations of all of them, accepted or
// refused alike by both.
// The old contracts are kept here as their last JSON Schema (old-*.json, the
// projections of contracts/messages.xml and verify/contracts/processors.xml
// before decision 17); the old side runs Python's jsonschema as the I/O test did.
// Records: JSON arrays of the I/O test's records, or JSON lines of
// verify/contract.mjs's {contract, value} or {type, event, data}.
//   node work/contracts-xsd/equivalence.mjs [RECORD_FILES...]   (from the project directory)
import {readFileSync, writeFileSync, existsSync} from 'node:fs';
import {execFileSync} from 'node:child_process';

import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {compileContracts, validate, messageSchema, inputSchema} from '../../verify/contract.mjs';
const recordFiles = process.argv.slice(2), messagesXSD = 'contracts/messages.xsd', processorsXSD = 'verify/contracts/processors.xsd';
const oldProvider = JSON.parse(readFileSync(new URL('old-messages.schema.json', import.meta.url), 'utf8'));
const oldVerify = JSON.parse(readFileSync(new URL('old-processors.json', import.meta.url), 'utf8'));
const provider = compileContracts([messagesXSD]);
const verify = compileContracts([processorsXSD]);

// --- cases -----------------------------------------------------------------
const cases = [];
const seen = new Set();
function add(contract, key, value, origin) {
  const id = contract + '\u0000' + JSON.stringify(key) + '\u0000' + JSON.stringify(value);
  if (seen.has(id)) return false;
  seen.add(id);
  cases.push({contract, key, value, origin});
  return true;
}
const providerKey = m => [m.type, m.event];

// Recorded records.
let recorded = 0;
for (const file of recordFiles) {
  if (!existsSync(file)) { console.log('missing records: ' + file); continue; }
  const text = readFileSync(file, 'utf8');
  const rows = file.endsWith('.json') ? JSON.parse(text) : text.split('\n').filter(Boolean).map(line => JSON.parse(line));
  for (const row of rows) {
    if (row.contract !== undefined) {
      // verify/contract.mjs's dump: {contract: the type's name, value}.
      const v = row.value;
      if (v?.type?.startsWith('urn:verify:')) recorded += add('verify-message', [v.type, v.event], v, 'record');
      else if (v?.type) recorded += add('provider-message', [v.type, v.event], v, 'record');
      else if (row.contract.startsWith('browser-input-')) recorded += add('provider-input', v.event, v, 'record');
      else recorded += add('provider-definition', row.contract, v, 'record');
    } else if (row.kind === 'message') recorded += add('provider-message', [row.type, row.event], {type: row.type, event: row.event, data: row.data}, 'record');
    else if (row.kind === 'configuration') recorded += add('provider-definition', 'configuration', row.data, 'record');
    else if (row.kind === 'browserInput') recorded += add('provider-input', row.data.event, row.data, 'record');
    else if (row.type?.startsWith('urn:verify:')) recorded += add('verify-message', [row.type, row.event], row, 'record');
    else if (row.type?.startsWith('urn:corpo:')) recorded += add('provider-message', [row.type, row.event], row, 'record');
    else throw Error('unknown record ' + JSON.stringify(row).slice(0, 200));
  }
}

// The fixtures the tests use (io-contract-compliance-test.mjs, verify-server-test.mjs).
const fixtures = [
  ['provider-message', ['urn:corpo:crypto', 'verify'], {type: 'urn:corpo:crypto', event: 'verify', data: {keyRef: 'corpo', jwt: 'fixture'}}],
  ['provider-message', ['urn:corpo:crypto', 'verify.ok'], {type: 'urn:corpo:crypto', event: 'verify.ok', data: {claims: {}}}],
  ['provider-input', 'google.callback', {event: 'google.callback', data: {requestId: 'fixture', state: 'state', browserBinding: 'browser', code: 'code', error: 'access_denied'}}],
  ['provider-definition', 'tokenRequest', {requestId: 'fixture', client_id: 'client', grant_type: 'authorization_code', authMethod: 'unsupported', authScheme: 'Digest'}],
  ['provider-definition', 'tokenRequest', {requestId: 'fixture', client_id: 'client', grant_type: 'authorization_code', authMethod: 'unsupported', authScheme: 'Digest credential-text'}],
  ['provider-definition', 'tokenRequest', {requestId: 'fixture', client_id: 'client', grant_type: 'authorization_code', authMethod: 'unsupported', authScheme: 'Bearer\r\nInjected: header'}],
  ['verify-message', ['urn:verify:crypto', 'crypto.pkce.ok'], {type: 'urn:verify:crypto', event: 'crypto.pkce.ok', data: {verifier: 'v', challenge: 'c', method: 'plain'}}],
  ['verify-message', ['urn:verify:sign-in', 'sign-in.navigated'], {type: 'urn:verify:sign-in', event: 'sign-in.navigated', data: {url: 'https://a.example/', method: 'GET', pages: [], extra: 1}}],
  ['verify-message', ['urn:verify:crypto', 'crypto.pkce.ok'], {type: 'urn:verify:crypto', event: 'crypto.pkce.ok', data: {verifier: 'v', challenge: 'c', method: 'S256'}}],
];
for (const [contract, key, value] of fixtures) add(contract, key, value, 'fixture');
// The configuration fixtures the I/O test derives from a recorded configuration.
const configuration = cases.find(c => c.contract === 'provider-definition' && c.key === 'configuration' && c.value.compatibilityProfiles?.length)?.value;
if (configuration) {
  const copy = () => JSON.parse(JSON.stringify(configuration));
  add('provider-definition', 'configuration', {...configuration, undeclared_policy_flag: true}, 'fixture');
  let bad = copy(); bad.compatibilityProfiles[0].selector = 42; add('provider-definition', 'configuration', bad, 'fixture');
  bad = copy(); bad.features.oidc = 'true'; add('provider-definition', 'configuration', bad, 'fixture');
  bad = copy(); bad.features.scopes = [42]; add('provider-definition', 'configuration', bad, 'fixture');
  bad = copy(); bad.features.undeclared_feature = true; add('provider-definition', 'configuration', bad, 'fixture');
}

// A generated instance of every contract: every property, and the required ones only.
function generate(schema, full, depth = 0) {
  if (!schema || depth > 6) return 'x';
  if (schema.const !== undefined) return schema.const;
  if (schema.enum) return schema.enum[0];
  if (schema.oneOf) return generate(schema.oneOf[0], full, depth + 1);
  const type = [schema.type].flat()[0];
  switch (type) {
    case 'object': {
      const out = {};
      for (const [key, sub] of Object.entries(schema.properties || {})) if (full || (schema.required || []).includes(key)) out[key] = generate(sub, full, depth + 1);
      return out;
    }
    case 'array': return Array.from({length: Math.max(1, schema.minItems || 0)}, () => generate(schema.items, full, depth + 1));
    case 'string': return schema.pattern?.startsWith('^[0-9]{4}') ? '2026-12-01' : schema.pattern ? 'Bearer' : 'a';
    case 'integer': return schema.minimum ?? 1;
    case 'number': return schema.minimum ?? 1.5;
    case 'boolean': return true;
    case 'null': return null;
    default: return 'x';
  }
}
for (const full of [true, false]) {
  for (const message of oldProvider.oneOf) add('provider-message', [message.properties.type.const, message.properties.event.const], generate(message, full), 'generated');
  for (const [name, schema] of Object.entries(oldProvider.$defs)) {
    if (name === 'browserInput') for (const branch of schema.oneOf) add('provider-input', branch.properties.event.const, generate(branch, full), 'generated');
    else add('provider-definition', name, generate(schema, full), 'generated');
  }
  for (const message of oldVerify.messages) add('verify-message', [message.processor, message.event], generate(message.schema, full), 'generated');
}
// Every value an enumeration allows, and the bounds of every number, at its path in a full instance.
function* paths(schema, path = []) {
  if (!schema || path.length > 8) return;
  if (schema.enum || schema.const !== undefined) yield [path, [...(schema.enum || [schema.const]), 'not-a-member']];
  if (schema.minimum !== undefined || schema.maximum !== undefined) yield [path, [schema.minimum, schema.maximum, (schema.minimum ?? 0) - 1, (schema.maximum ?? 0) + 1, (schema.minimum ?? 0) + 0.5].filter(v => v !== undefined && !Number.isNaN(v))];
  if (schema.maxItems !== undefined) yield [path, [Array.from({length: schema.maxItems}, () => generate(schema.items, true)), Array.from({length: schema.maxItems + 1}, () => generate(schema.items, true))]];
  for (const [key, sub] of Object.entries(schema.properties || {})) yield* paths(sub, [...path, key]);
  if (schema.items) yield* paths(schema.items, [...path, 0]);
  for (const branch of schema.oneOf || []) yield* paths(branch, path);
}
function setAt(value, path, replacement) {
  const copy = JSON.parse(JSON.stringify(value));
  if (!path.length) return replacement;
  let node = copy;
  for (const step of path.slice(0, -1)) { if (node[step] === undefined || node[step] === null || typeof node[step] !== 'object') return null; node = node[step]; }
  node[path.at(-1)] = replacement;
  return copy;
}
const enumerated = (contract, key, schema) => { const full = generate(schema, true); for (const [path, values] of paths(schema)) for (const v of values) { const value = setAt(full, path, v); if (value) add(contract, key, value, 'generated'); } };
for (const message of oldProvider.oneOf) enumerated('provider-message', [message.properties.type.const, message.properties.event.const], message);
for (const [name, schema] of Object.entries(oldProvider.$defs)) {
  if (name === 'browserInput') for (const branch of schema.oneOf) enumerated('provider-input', branch.properties.event.const, branch);
  else enumerated('provider-definition', name, schema);
}
for (const message of oldVerify.messages) enumerated('verify-message', [message.processor, message.event], message.schema);

// Conditional branches the generator misses.
add('provider-message', ['urn:corpo:authentication', 'authentication.started'], {type: 'urn:corpo:authentication', event: 'authentication.started', data: {state: 's', ok: true, issuer: 'i', subject: 'u', auth_time: 1}}, 'generated');
add('provider-message', ['urn:corpo:authentication', 'authentication.started'], {type: 'urn:corpo:authentication', event: 'authentication.started', data: {state: 's', ok: false, error: 'access_denied'}}, 'generated');
add('provider-message', ['urn:corpo:authentication', 'authentication.completed'], {type: 'urn:corpo:authentication', event: 'authentication.completed', data: {ok: false, error: 'access_denied'}}, 'generated');
add('provider-input', 'google.callback', {event: 'google.callback', data: {requestId: 'r', state: 's', browserBinding: 'b', error: 'access_denied'}}, 'generated');
add('provider-definition', 'authorizationRequest', {requestId: 'r', flow: 'f', browserBinding: 'b', client_id: 'c', response_type: 'id_token'}, 'generated');
add('provider-definition', 'authorizationRequest', {requestId: 'r', flow: 'f', browserBinding: 'b', client_id: 'c', response_type: 'code', code_challenge: 'x', code_challenge_method: 'S256'}, 'generated');

// Mutations: every key removed, an undeclared key added, every value replaced
// by one of each JSON type and the boundary values the contracts use.
const replacements = [null, '', 'x', 'a', 0, -1, 1, 8, 9, 1.5, 10001, 1e21, true, false, [], {}, ['x'], [''], ['x', 'x'], [42], {a: 1},
  'S256', 'plain', 'code', 'id_token', '2026-12-01', '2026-12-1', 'Bearer', 'Digest credential-text', 'true', 'urn:corpo:clock', 'GET', 'corpo', 'RS256', 'oauth21'];
function* mutations(value, depth = 0) {
  if (depth > 5) return;
  if (Array.isArray(value)) {
    if (value.length) { yield []; yield [...value, value[0]]; yield [...value, 'x']; yield value.slice(1); }
    for (let i = 0; i < Math.min(value.length, 3); i++) for (const m of mutations(value[i], depth + 1)) { const copy = [...value]; copy[i] = m; yield copy; }
  } else if (value && typeof value === 'object') {
    yield {...value, undeclared_x: 1};
    for (const key of Object.keys(value)) {
      const {[key]: _, ...rest} = value; yield rest;
      for (const r of replacements) yield {...value, [key]: r};
      if (value[key] && typeof value[key] === 'object') for (const m of mutations(value[key], depth + 1)) yield {...value, [key]: m};
    }
  }
}
const bases = cases.filter(c => c.origin !== 'mutation');
// One record of each shape is mutated (records of one shape mutate alike).
const shape = v => Array.isArray(v) ? '[' + v.slice(0, 3).map(shape).join(',') + ']' : v && typeof v === 'object' ? '{' + Object.keys(v).sort().map(k => k + ':' + shape(v[k])).join(',') + '}' : v === null ? 'null' : typeof v;
const shapes = new Set();
let mutated = 0;
for (const base of bases) {
  const id = base.contract + JSON.stringify(base.key) + shape(base.value);
  if (shapes.has(id)) continue;
  shapes.add(id);
  let count = 0;
  for (const m of mutations(base.value)) { if (add(base.contract, base.key, m, 'mutation')) { mutated++; if (++count >= (base.origin === 'record' ? 300 : 1500)) break; } }
}

// --- the new contracts --------------------------------------------------------
function newValid(c) {
  if (c.contract === 'provider-message') { const m = messageSchema(provider, c.key[0], c.key[1]); return !!m && validate(m.schema, c.value).length === 0; }
  if (c.contract === 'provider-input') { const s = inputSchema(provider, c.value?.event); return !!s && validate(s, c.value).length === 0; }
  if (c.contract === 'provider-definition') return validate(provider.definitions[c.key], c.value).length === 0;
  if (c.contract === 'verify-message') {
    // The verifier selects by processor, event and direction; the value's own type and event pick the message.
    const m = verify.messages.find(x => x.processor === c.key[0] && x.event === c.key[1]);
    return !!m && validate(m.schema, c.value).length === 0;
  }
}
let started = performance.now();
const fresh = cases.map(newValid);
const newMs = performance.now() - started;

// --- the old contracts (Python jsonschema, as the I/O test ran them) -----------
const python = String.raw`
import json,sys
from jsonschema import Draft202012Validator
data=json.load(open(sys.argv[1]));provider=data['provider'];verify=data['verify']
messages={(p['properties']['type']['const'],p['properties']['event']['const']):Draft202012Validator(p) for p in provider['oneOf']}
defs={k:Draft202012Validator(v) for k,v in provider['$defs'].items()}
vmessages={}
for m in verify['messages']:vmessages.setdefault((m['processor'],m['event']),Draft202012Validator(m['schema']))
out=[]
for c in data['cases']:
 v=c['value'];k=c['key']
 if c['contract']=='provider-message':
  val=messages.get(tuple(k))
  out.append(bool(val) and val.is_valid(v))
 elif c['contract']=='provider-input':out.append(defs['browserInput'].is_valid(v))
 elif c['contract']=='provider-definition':out.append(defs[k].is_valid(v))
 else:
  val=vmessages.get(tuple(k))
  out.append(bool(val) and val.is_valid(v))
json.dump(out,sys.stdout)
`;
const input = join(tmpdir(), 'contracts-equivalence-' + process.pid + '.json');
writeFileSync(input, JSON.stringify({provider: oldProvider, verify: oldVerify, cases}));
started = performance.now();
const old = JSON.parse(execFileSync('python3', ['-c', python, input], {encoding: 'utf8', maxBuffer: 1 << 28}));
const oldMs = performance.now() - started;

// --- compare -----------------------------------------------------------------------
const differences = cases.map((c, i) => ({...c, old: old[i], new: fresh[i]})).filter(c => c.old !== c.new);
const count = (filter) => cases.filter(filter).length;
const summary = {
  cases: cases.length, recorded, fixtures: count(c => c.origin === 'fixture'), generated: count(c => c.origin === 'generated'), mutations: mutated,
  accepted: old.filter(Boolean).length, refused: old.filter(x => !x).length,
  byContract: Object.fromEntries(['provider-message', 'provider-input', 'provider-definition', 'verify-message'].map(k => [k, count(c => c.contract === k)])),
  differences: differences.length, newMs: Math.round(newMs), oldMs: Math.round(oldMs),
};
console.log(JSON.stringify(summary, null, 1));
for (const d of differences.slice(0, 40)) console.log(d.old ? 'OLD ACCEPTS' : 'NEW ACCEPTS', d.contract, JSON.stringify(d.key), d.origin, JSON.stringify(d.value).slice(0, 400));
writeFileSync(join(tmpdir(), 'contracts-equivalence-differences.json'), JSON.stringify(differences, null, 1));
process.exitCode = differences.length ? 1 : 0;
