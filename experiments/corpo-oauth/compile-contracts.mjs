// Compiles the message contracts (docs/CONTRACTS.md) with sxml, as the tests
// do, and checks that the verifier's copy of the shared JSON types is the
// canonical one. Nothing is generated: the XSD is what every validator reads,
// and there is no JSON Schema projection (an assertion is XPath, which JSON
// Schema cannot express exactly).
import {readFileSync} from 'node:fs';
import {compileContracts} from './verify/contract.mjs';

if (readFileSync('verify/contracts/json.xsd', 'utf8') !== readFileSync('contracts/json.xsd', 'utf8'))
  throw Error('verify/contracts/json.xsd must be a copy of contracts/json.xsd');
const provider = compileContracts(['contracts/messages.xsd']);
const verifier = compileContracts(['verify/contracts/processors.xsd']);
const lab = compileContracts(['contracts/lab-page.xsd']);
console.log(`Compiled ${provider.messages.length} provider and lab message contracts, ${provider.inputs.length} browser inputs and ${Object.keys(provider.definitions).length} data types (contracts/messages.xsd), and ${verifier.messages.length} verifier messages of ${verifier.processors.length} processors (verify/contracts/processors.xsd), and ${lab.messages.length} lab page messages (contracts/lab-page.xsd)`);
