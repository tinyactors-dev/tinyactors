// The client verifier for MCP clients (verify/charts/client-mcp.scxml): this
// project's MCP client chart, run in the lab and bridged to the real network,
// passes over real HTTPS; each mutant fails the claims it breaks and no other.
// Includes what an MCP client publishes (its Client ID Metadata Document, read
// over HTTPS with the http probe), its private_key_jwt assertions, signed
// protected resource metadata and client information a person enters. Each
// check names its case of scenarios/verify-client-mcp.xml.
import {suite,runAll,failed,status,set,mutantCaught} from './verify/client-test-kit.mjs';

const {check,finish}=suite('scenarios/verify-client-mcp.xml');
const MCP='verify/targets/client-lab-mcp.xml';
const PKCE=['oauth21-17-b0268','oauth21-13-b0255','rfc9700-b0110','oauth21-17-b0261','oauth21-13-b0248'];
const CSRF=['oauth21-17-b0139','oauth21-13-b0130','rfc9700-b0103'];
const ISS=['rfc9207-b0042','rfc9207-b0043','rfc9207-b0051','oauth21-17-b0526','rfc9700-b0250','oauth21-17-b0523','rfc9700-b0244'];
const CERT=['oauth21-17-b0438','oauth21-13-b0422','rfc6750-b0167','rfc8414-b0139'];
const LEAKS=['oauth21-17-b0437','oauth21-13-b0421','rfc6750-b0166'];
const MUTANTS={
  'no-state':[CSRF,[]],
  'no-pkce':[PKCE,[]],
  'no-resource':[['mcp-auth-b0040','mcp-auth-b0041','mcp-auth-b0042','mcp-security-b0012'],['mcp-auth-b0051','oauth21-17-b0330']],
  'token-in-query':[set('mcp-auth-b0049','mcp-auth-b0050','oauth21-17-b0360',LEAKS),['mcp-auth-b0051','oauth21-17-b0330']],
  'ignore-iss':[ISS,[]],
  'ignore-state':[CSRF,[]],
  'no-tls-validation':[set(CERT,'rfc9728-b0117'),[]],
  'ignore-pkce-metadata':[['mcp-security-b0016','mcp-security-b0017'],[]],
  'ignore-prm-resource':[['rfc9728-b0079','rfc9728-b0080','rfc9728-b0118','rfc9728-b0109','rfc9728-b0111','rfc9728-b0112','rfc8414-b0121'],[]],
  'drop-signed-metadata':[['rfc9728-b0082'],[]],
  'document-with-secret':[['cimd-03-b0030'],[]],
  'document-with-private-key':[['cimd-03-b0032'],['mcp-registration-b0019']],
  'document-from-request':[['cimd-03-b0048'],[]],
};
const {base:[mcpRun],mutants}=await runAll([[MCP]],MCP,MUTANTS);

check('The verifier passes this project\'s MCP client chart over real HTTPS: no claim fails',failed(mcpRun).length===0,JSON.stringify(failed(mcpRun).map(c=>[c,mcpRun.verdicts[c].observation])));
check('Every message of the MCP client verifier conforms to the processor contracts',mcpRun.errors.length===0,JSON.stringify(mcpRun.errors));
check('The MCP client verifier judges discovery, scope selection, the resource, registration, step-up, refresh and the metadata checks of the MCP client chart',
  ['mcp-as-discovery-b0008','mcp-as-discovery-b0012','mcp-auth-b0038','mcp-auth-b0039','mcp-auth-b0042','mcp-auth-b0052','mcp-auth-b0054','mcp-auth-b0061','mcp-registration-b0011','mcp-registration-b0012','mcp-registration-b0013','mcp-security-b0016','mcp-security-b0017','rfc9728-b0080','rfc9728-b0110','rfc9728-b0112','rfc9728-b0126','rfc9728-b0117'].every(c=>status(mcpRun,c)==='passed'),JSON.stringify(mcpRun.verdicts));
check('The verifier reads the client\'s metadata document over HTTPS and judges what it publishes, and its private_key_jwt assertions',
  ['cimd-03-b0023','cimd-03-b0027','cimd-03-b0030','cimd-03-b0032','cimd-03-b0048','mcp-registration-b0015','mcp-registration-b0018','mcp-registration-b0019'].every(c=>status(mcpRun,c)==='passed'),JSON.stringify(mcpRun.verdicts));
check('Signed protected resource metadata is used when valid and refused when its signature or issuer is not, and a person can enter client information',
  ['rfc9728-b0082','mcp-registration-b0014','mcp-registration-b0027'].every(c=>status(mcpRun,c)==='passed')&&mcpRun.rounds.filter(r=>/signed protected resource metadata/.test(r.round)).length===3,JSON.stringify(['rfc9728-b0082','mcp-registration-b0014'].map(c=>mcpRun.verdicts[c])));
for(const [mutant,expected] of Object.entries(MUTANTS)){const {ok,detail}=mutantCaught(mutants[mutant],mcpRun,expected);check('Mutant '+mutant+' of the MCP client fails the claims it breaks and no other',ok,detail)}
finish('evidence/verify-client-mcp.xml','verify client (MCP): '+Object.keys(MUTANTS).length+' mutants caught');
