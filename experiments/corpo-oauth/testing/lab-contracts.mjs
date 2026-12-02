// The lab's device platform messages (urn:corpo:platform) checked against their
// contracts (contracts/messages.xsd, with sxml through verify/contract.mjs)
// while the lab runs under Node: lab/processors.mjs calls check() for every
// request a chart makes of its platform and every reply the platform gives,
// and a message outside its contract throws, so the test running the lab
// fails (docs/PLAN.md, decisions 14 and 17). In the browser the check is off:
// it would add sxml's module to the lab page. The provider's own messages are
// checked by io-contract-compliance-test.mjs. The schema is compiled once, when
// this module is first imported.
import {fileURLToPath} from 'node:url';
import {compileContracts, checkMessage} from '../verify/contract.mjs';

const contracts = compileContracts([fileURLToPath(new URL('../contracts/messages.xsd', import.meta.url))]);

/** Throws unless {type, event, data} is a declared message of its processor. */
export function check(type, event, data) {
  checkMessage(contracts, type, event, data);
}
