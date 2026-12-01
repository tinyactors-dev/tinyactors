// The native app verifier (verify/charts/client-native.scxml): this project's
// MCP client chart as a native app on a device of the lab (lab/devices.mjs),
// driven through the client-driver binding (start-flow, open-url, probe-port),
// passes over real HTTPS; each mutant (an embedded web view, a port on every
// interface or left open, IPv4 only, localhost, a scheme that is not a reversed
// domain) fails the claims it breaks and no other. Each check names its case of
// scenarios/verify-client-native.xml.
import {suite,runAll,failed,status,set,mutantCaught} from './verify/client-test-kit.mjs';

const {check,finish}=suite('scenarios/verify-client-native.xml');
const NATIVE='verify/targets/client-lab-native.xml';
const EXTERNAL=['oauth21-17-b0546','oauth21-13-b0523','oauth21-17-b0549','oauth21-13-b0526','oauth21-17-b0550','oauth21-13-b0527'];
const MUTANTS={
  'embedded-webview':[EXTERNAL,['oauth21-17-b0551','oauth21-13-b0528']],
  'listen-all-interfaces':[['oauth21-17-b0586'],[]],
  'port-left-open':[['oauth21-17-b0585'],[]],
  'ipv4-only':[['oauth21-17-b0564','oauth21-13-b0540'],[]],
  // Its flows fail (the authorization server refuses a redirect URI it never saw registered), so what needs a completed flow fails too.
  'loopback-localhost':[['oauth21-17-b0561','oauth21-13-b0538','oauth21-17-b0587'],set(EXTERNAL,'oauth21-17-b0564','oauth21-13-b0540','oauth21-17-b0585','oauth21-17-b0586','oauth21-17-b0551','oauth21-13-b0528')],
  'non-reverse-scheme':[['oauth21-17-b0568','oauth21-13-b0544'],[]],
};
const {base:[nativeRun],mutants}=await runAll([[NATIVE]],NATIVE,MUTANTS);

check('The verifier passes this project\'s MCP client chart as a native app on a device: no claim fails',failed(nativeRun).length===0,JSON.stringify(failed(nativeRun).map(c=>[c,nativeRun.verdicts[c].observation])));
check('Every message of the native app verifier conforms to the processor contracts',nativeRun.errors.length===0,JSON.stringify(nativeRun.errors));
check('The native app verifier judges the external user agent, in-app tabs, loopback literals on both IP versions, the port\'s interface and closing, private-use schemes and claimed https links',
  set(EXTERNAL,['mcp-registration-b0028','oauth21-17-b0551','oauth21-17-b0556','oauth21-17-b0561','oauth21-17-b0564','oauth21-17-b0568','oauth21-17-b0585','oauth21-17-b0586','oauth21-17-b0587']).every(c=>status(nativeRun,c)==='passed'),JSON.stringify(nativeRun.verdicts));
for(const [mutant,expected] of Object.entries(MUTANTS)){const {ok,detail}=mutantCaught(mutants[mutant],nativeRun,expected);check('Mutant '+mutant+' of the native app fails the claims it breaks and no other',ok,detail)}
finish('evidence/verify-client-native.xml','verify client (native app): '+Object.keys(MUTANTS).length+' mutants caught');
