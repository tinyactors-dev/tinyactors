// The verifier's processor contracts (verify/contracts/processors.xml) and a
// validator for the JSON Schema subset they use. Every message a verifier chart
// sends to a processor, and every reply or event a processor gives, is checked
// against its message's schema; a message outside the contract is refused.
import {execFileSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {sxmlPath} from '../toolchain.mjs';

const here = fileURLToPath(new URL('.', import.meta.url));

export function loadContracts() {
  const json = execFileSync(sxmlPath(), [
    'xquery', '--context-item=' + here + 'contracts/processors.xml', '--method=json',
    here + 'contracts/processors-json.xq',
  ], {encoding: 'utf8'});
  const contracts = JSON.parse(json);
  for (const message of contracts.messages) checkKeywords(message.schema, message.id);
  return contracts;
}

// The keywords the contracts may use. A schema with another keyword is refused
// when the contracts load, so the validator below never silently ignores one.
const KEYWORDS = new Set(['$schema', 'type', 'properties', 'required', 'additionalProperties',
  'items', 'const', 'enum', 'minimum', 'maximum', 'minLength']);

function checkKeywords(schema, where) {
  if (typeof schema !== 'object' || schema === null) return;
  for (const [key, value] of Object.entries(schema)) {
    if (!KEYWORDS.has(key)) throw Error(`${where}: unsupported schema keyword ${key}`);
    if (key === 'properties') for (const [name, sub] of Object.entries(value)) checkKeywords(sub, where + '.' + name);
    if (key === 'items' || (key === 'additionalProperties' && typeof value === 'object')) checkKeywords(value, where + '[]');
  }
}

function typeOf(value) {
  if (value === null) return 'null';
  if (Array.isArray(value)) return 'array';
  if (typeof value === 'number') return Number.isInteger(value) ? 'integer' : 'number';
  return typeof value;
}

// Returns the list of violations (empty when the value is valid).
export function validate(schema, value, path = '$') {
  const errors = [];
  if ('const' in schema && JSON.stringify(schema.const) !== JSON.stringify(value)) errors.push(`${path}: must be ${JSON.stringify(schema.const)}`);
  if (schema.enum && !schema.enum.some(candidate => JSON.stringify(candidate) === JSON.stringify(value))) errors.push(`${path}: must be one of ${schema.enum.join(', ')}`);
  if (schema.type) {
    const actual = typeOf(value);
    const ok = actual === schema.type || (schema.type === 'number' && actual === 'integer');
    if (!ok) { errors.push(`${path}: must be ${schema.type}, is ${actual}`); return errors; }
  }
  if (typeof value === 'string' && schema.minLength !== undefined && value.length < schema.minLength) errors.push(`${path}: too short`);
  if (typeof value === 'number') {
    if (schema.minimum !== undefined && value < schema.minimum) errors.push(`${path}: below ${schema.minimum}`);
    if (schema.maximum !== undefined && value > schema.maximum) errors.push(`${path}: above ${schema.maximum}`);
  }
  if (Array.isArray(value) && schema.items) value.forEach((item, index) => errors.push(...validate(schema.items, item, `${path}[${index}]`)));
  if (typeOf(value) === 'object') {
    const properties = schema.properties || {};
    for (const name of schema.required || []) if (!(name in value)) errors.push(`${path}: missing ${name}`);
    for (const [name, item] of Object.entries(value)) {
      if (properties[name]) errors.push(...validate(properties[name], item, `${path}.${name}`));
      else if (schema.additionalProperties === false) errors.push(`${path}: unexpected ${name}`);
      else if (typeof schema.additionalProperties === 'object') errors.push(...validate(schema.additionalProperties, item, `${path}.${name}`));
    }
  }
  return errors;
}

// The schema of one message, by processor URI, event and direction.
export function messageSchema(contracts, processor, event, directions) {
  return contracts.messages.find(message => message.processor === processor && message.event === event && directions.includes(message.direction));
}
