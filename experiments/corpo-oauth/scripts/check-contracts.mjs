// Checks JSON records against the canonical contracts (contracts/messages.xsd,
// with sxml through verify/contract.mjs), for callers outside Node
// (validate-evidence.py). Standard input: a JSON array of {kind, value}, kind
// 'message' ({type, event, data}), 'browserInput' ({event, data}) or a data
// type's name ('configuration', 'tokenRequest', ...). Prints the number
// checked; exits 1 with every invalid record's first violation.
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {compileContracts, validate, messageSchema, inputSchema} from '../verify/contract.mjs';

const contracts = compileContracts([fileURLToPath(new URL('../contracts/messages.xsd', import.meta.url))]);
const items = JSON.parse(readFileSync(0, 'utf8'));
const problems = [];
items.forEach(({kind, value}, n) => {
  const schema = kind === 'message' ? messageSchema(contracts, value?.type, value?.event)?.schema
    : kind === 'browserInput' ? inputSchema(contracts, value?.event) : contracts.definitions[kind];
  const errors = schema ? validate(schema, value) : [`no ${kind} contract for ${JSON.stringify([value?.type, value?.event].filter(Boolean))}`];
  if (errors.length) problems.push(`record ${n} (${kind}): ${errors[0]}`);
});
if (problems.length) { console.error(problems.join('\n')); process.exit(1); }
console.log(items.length);
