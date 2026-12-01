// The client verifier for OAuth clients (verify/charts/client-oauth.scxml),
// proven three ways, as work/VERIFIER-BRIEF.md asks: this project's OAuth
// client chart, run in the lab and bridged to the real network, passes over
// real HTTPS; each mutant (a small proxy around the real client) fails the
// claims it breaks and no other; an independent client written with
// oauth4webapi is verified too. The MCP, relying party and native app
// verifiers have stages of their own (verify-client-mcp-test.mjs,
// verify-client-rp-test.mjs, verify-client-native-test.mjs). Each check names
// its case of scenarios/verify-client.xml.
import {suite,runAll,failed,status,set,mutantCaught} from './verify/client-test-kit.mjs';

const {check,finish}=suite('scenarios/verify-client.xml');
const OAUTH='verify/targets/client-lab-oauth.xml',INDEPENDENT='verify/targets/client-oauth4webapi.xml';
const PKCE=['oauth21-17-b0268','oauth21-13-b0255','rfc9700-b0110','oauth21-17-b0261','oauth21-13-b0248','oauth21-17-b0461','oauth21-13-b0445','oauth21-17-b0284','oauth21-13-b0271'];
const CSRF=['oauth21-17-b0139','oauth21-13-b0130','rfc9700-b0103'];
const ISS=['rfc9207-b0042','rfc9207-b0043','rfc9207-b0051','oauth21-17-b0526','rfc9700-b0250','oauth21-17-b0523','rfc9700-b0244'];
const CERT=['oauth21-17-b0438','oauth21-13-b0422','rfc6750-b0167','rfc8414-b0139'];
const LEAKS=['oauth21-17-b0437','oauth21-13-b0421','rfc6750-b0166'];
const MUTANTS={
  'no-state':[CSRF,[]],
  'no-pkce':[PKCE,[]],
  'plain-pkce':[PKCE,[]],
  'no-resource':[['rfc8707-b0027','rfc8707-b0030'],[]],
  'token-in-query':[set('oauth21-17-b0360','rfc6750-b0077','oauth21-13-b0363','rfc6750-b0091',LEAKS),['oauth21-17-b0330','rfc6750-b0082','rfc6750-b0090']],
  // (A client that ignores iss also does not rely on it where it is offered.)
  'ignore-iss':[set(ISS,'oauth21-13-b0498'),['oauth21-17-b0532','oauth21-13-b0511','rfc9700-b0256']],
  'ignore-state':[CSRF,[]],
  'no-tls-validation':[CERT,[]],
  'ignore-metadata-issuer':[['rfc8414-b0118','rfc8414-b0144','oidc-discovery-b0124','rfc8414-b0123','rfc8414-b0124'],[]],
  'ignore-redirect-uri':[['oauth21-17-b0529','oauth21-13-b0508','rfc9700-b0253','rfc9700-b0107'],[]],
};
const {base:[oauthRun,independent],mutants}=await runAll([[OAUTH],[INDEPENDENT]],OAUTH,MUTANTS);

check('The verifier passes this project\'s OAuth client chart over real HTTPS: no claim fails',failed(oauthRun).length===0,JSON.stringify(failed(oauthRun).map(c=>[c,oauthRun.verdicts[c].observation])));
check('Every message of the client verifier charts conforms to the processor contracts',oauthRun.errors.length===0&&independent.errors.length===0,JSON.stringify(oauthRun.errors.concat(independent.errors)));
check('The OAuth client verifier judges PKCE, state, the resource, the bearer header, TLS, refresh, revocation and the mix-up defenses of the OAuth client chart',
  ['oauth21-17-b0268','oauth21-17-b0139','rfc8707-b0027','oauth21-17-b0360','oauth21-17-b0439','oauth21-17-b0349','rfc7009-b0142','rfc9207-b0043','oauth21-17-b0529','rfc8414-b0124','oauth21-17-b0438'].every(c=>status(oauthRun,c)==='passed'),JSON.stringify(oauthRun.verdicts));
const refused=oauthRun.rounds.filter(r=>/untrusted|another host/.test(r.round));
// (A handshake the client aborts may reach the listener after the client has reported, so not every round sees it.)
check('A client that refuses a certificate aborts the handshake at the verifier\'s listener, and no request follows',
  refused.length>=3&&refused.every(r=>!/untrusted \/|wronghost \//.test(r.requests))&&refused.some(r=>r.handshakes.length>0),JSON.stringify(refused.map(r=>[r.round,r.handshakes,r.requests])));
check('The report lists the claims of the role no chart checks, with the reason, and claims no more than it ran',
  oauthRun.unchecked.every(u=>u.reason.length>20&&!oauthRun.verdicts[u.claim]),JSON.stringify(oauthRun.unchecked.slice(0,3)));
for(const [mutant,expected] of Object.entries(MUTANTS)){const {ok,detail}=mutantCaught(mutants[mutant],oauthRun,expected);check('Mutant '+mutant+' of the OAuth client fails the claims it breaks and no other',ok,detail)}
check('The verifier runs every round against a client written with oauth4webapi, over the same contracts',independent.rounds.length===oauthRun.rounds.length&&Object.keys(independent.verdicts).length===Object.keys(oauthRun.verdicts).length);
check('The oauth4webapi client refuses the mix-up, a foreign state, a missing iss, metadata of another issuer and untrusted certificates, and uses PKCE, state, the resource and the bearer header',
  set(ISS,CSRF,PKCE.slice(0,5),['rfc9207-b0044','rfc8414-b0118','oauth21-17-b0438','rfc8414-b0139','rfc8707-b0027','oauth21-17-b0360','oauth21-17-b0439','oauth21-17-b0349','rfc7009-b0043']).every(c=>status(independent,c)==='passed'),
  JSON.stringify(Object.fromEntries(Object.entries(independent.verdicts).filter(([,v])=>v.status!=='passed'))));
check('oauth4webapi compares the metadata issuer after URL normalization (new URL(issuer).href), not code point by code point: rfc8414-b0123 and b0124 fail, and nothing else',
  JSON.stringify(failed(independent).sort())===JSON.stringify(['rfc8414-b0123','rfc8414-b0124']),JSON.stringify(failed(independent).map(c=>[c,independent.verdicts[c].observation])));
finish('evidence/verify-client.xml','verify client (OAuth): '+Object.keys(MUTANTS).length+' mutants caught');
