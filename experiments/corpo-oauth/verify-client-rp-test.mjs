// The relying party verifier (verify/charts/client-rp.scxml): the verifier is
// the OpenID Provider and the WebFinger host. This project's relying party
// (charts/rp-discovery.scxml, oidc-rp.scxml, oidc-rp-id-token.scxml), run in
// the lab and bridged to the real network, passes over real HTTPS; each mutant
// (a broken check of the ID token, the hashes, UserInfo, the identifier form,
// the configuration, TLS) fails the claims it breaks and no other; an
// independent relying party written with oauth4webapi is verified too. Each
// check names its case of scenarios/verify-client-rp.xml.
import {suite,runAll,failed,status,set,mutantCaught} from './verify/client-test-kit.mjs';

const {check,finish}=suite('scenarios/verify-client-rp.xml');
const RP='verify/targets/client-lab-rp.xml',INDEPENDENT='verify/targets/client-oauth4webapi-rp.xml';
const IMPLICIT=['oidc-core-b0283','oidc-core-b0284','oidc-core-b0285','oidc-core-b0286','oidc-core-b0301'];
const CODE=['oidc-core-b0219','oidc-core-b0221','oidc-core-b0228'];
const MUTANTS={
  'rp-no-signature-check':[set('oidc-core-b0303',IMPLICIT),['oidc-core-b0427','oidc-core-b0423']],
  'rp-ignore-nonce':[set('oidc-core-b0304','oidc-core-b0240',IMPLICIT),CODE],
  'rp-ignore-audience':[set('oidc-core-b0232',IMPLICIT),set('oidc-core-b0234',CODE)],
  'rp-ignore-expiry':[set('oidc-core-b0238',IMPLICIT),CODE],
  'rp-ignore-issuer':[set('oidc-core-b0231',IMPLICIT),CODE],
  'rp-ignore-hashes':[set('oidc-core-b0289','oidc-core-b0293','oidc-core-b0287',IMPLICIT,'oidc-core-b0347','oidc-core-b0351','oidc-core-b0344','oidc-core-b0339'),[]],
  'rp-ignore-userinfo-subject':[['oidc-core-b0416','oidc-core-b0423'],[]],
  'rp-no-csrf':[['oidc-discovery-b0030'],[]],
  'ignore-metadata-issuer':[['oidc-discovery-b0138'],[]],
  'no-tls-validation':[['oidc-discovery-b0137'],[]],
};
const {base:[rpRun,independent],mutants}=await runAll([[RP],[INDEPENDENT]],RP,MUTANTS);

check('The verifier passes this project\'s relying party over real HTTPS: no claim fails',failed(rpRun).length===0,JSON.stringify(failed(rpRun).map(c=>[c,rpRun.verdicts[c].observation])));
check('Every message of the relying party verifier conforms to the processor contracts',rpRun.errors.length===0&&independent.errors.length===0,JSON.stringify(rpRun.errors.concat(independent.errors)));
check('The relying party verifier judges issuer discovery, the Implicit, Hybrid and code flows\' ID token checks, at_hash, c_hash and UserInfo',
  set(IMPLICIT,CODE,['oidc-discovery-b0023','oidc-discovery-b0030','oidc-discovery-b0031','oidc-discovery-b0044','oidc-discovery-b0051','oidc-discovery-b0137','oidc-discovery-b0138','oidc-core-b0231','oidc-core-b0232','oidc-core-b0238','oidc-core-b0240','oidc-core-b0293','oidc-core-b0303','oidc-core-b0304','oidc-core-b0351','oidc-core-b0409','oidc-core-b0410','oidc-core-b0416','oidc-core-b0423','oidc-core-b0427']).every(c=>status(rpRun,c)==='passed'),JSON.stringify(rpRun.verdicts));
for(const [mutant,expected] of Object.entries(MUTANTS)){const {ok,detail}=mutantCaught(mutants[mutant],rpRun,expected);check('Mutant '+mutant+' of the relying party fails the claims it breaks and no other',ok,detail)}
check('The verifier runs every round against a relying party written with oauth4webapi: it passes the code flow\'s checks and UserInfo, and the rounds of flows it does not claim are not-claimed',
  failed(independent).length===0&&set(CODE,['oidc-core-b0231','oidc-core-b0232','oidc-core-b0238','oidc-core-b0240','oidc-core-b0416','oidc-core-b0423','oidc-core-b0427','oidc-discovery-b0138','oidc-discovery-b0137']).every(c=>status(independent,c)==='passed')&&IMPLICIT.every(c=>status(independent,c)==='not-claimed'),
  JSON.stringify(Object.fromEntries(Object.entries(independent.verdicts).filter(([,v])=>v.status!=='passed'&&v.status!=='not-claimed'))));
finish('evidence/verify-client-rp.xml','verify client (relying party): '+Object.keys(MUTANTS).length+' mutants caught');
