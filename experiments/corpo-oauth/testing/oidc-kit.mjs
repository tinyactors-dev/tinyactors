// Test-only helpers of the oidc workstream's tests: an OpenID provider on the
// deterministic processors, its users signing in through the authentication
// processor (so a test chooses the End-User's Claims), consent, the token and
// UserInfo endpoints. No production code imports this.
import assert from 'node:assert/strict';
import {authorizationParams,authorizationURL} from './authorization-navigation.mjs';
import {hash} from './deterministic-adapters.mjs';

export const VERIFIER='v'.repeat(43);
export const CHALLENGE=hash(VERIFIER);

export function oidcKit(driver,adapters,random) {
  const kit={
    /** A client registered through the register chart, under cfg. */
    async register(metadata,cfg=driver.cfg){const saved=driver.cfg;driver.cfg=cfg;try{const r=(await driver.start('register',metadata)).response;assert.equal(r.status,201,JSON.stringify(r.body));return r.body}finally{driver.cfg=saved}},
    /** Client metadata whose registration the registration workstream validates,
        written to the client's stored record (what a registration stores). */
    patchClient(clientId,metadata){const key=JSON.stringify(['clients',clientId]),record=adapters.records.get(key);assert.ok(record,'no client '+clientId);record.value={...record.value,...metadata};record.version++;return record.value},
    request(client,extra={}){return {client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'openid',state:random(),nonce:random(),code_challenge:CHALLENGE,code_challenge_method:'S256',prompt:'consent',flow:random(),browserBinding:random(),...extra}},
    /** An authorization request through sign-in (with the End-User's profile and
        identity) and consent; returns {req, response, actor, params}. */
    async authorize(client,extra={},{profile=null,identity={},approve=true}={}){
      const req=kit.request(client,extra),start=await driver.start('authorize',req);
      if(start.response.body?.view!=='authentication_redirect')return {req,response:start.response,actor:start.actor,params:safeParams(start.response)};
      const state=start.response.body.state;
      const signedIn=await driver.input(start.actor,'authentication.callback',{state,browserBinding:req.browserBinding,code:adapters.issueAuthenticationCode(state,{...(profile?{profile}:{}),...identity})});
      if(signedIn.body?.view!=='consent')return {req,response:signedIn,actor:start.actor,params:safeParams(signedIn)};
      const response=await driver.input(start.actor,'consent.submit',{csrf:signedIn.body.csrf,approve,browserBinding:req.browserBinding});
      return {req,response,actor:start.actor,params:safeParams(response)};
    },
    async token(client,code,extra={}){return (await driver.start('token',{grant_type:'authorization_code',code,code_verifier:VERIFIER,client_id:client.client_id,redirect_uri:client.redirect_uris[0],...extra})).response},
    async userinfo(bearer){return (await driver.start('userinfo',{bearer})).response},
    async verify(jwt){const result=await adapters.verifyJWT('corpo',jwt);assert.ok(result.valid,'a valid provider JWT');return result.claims},
    /** The code flow end to end: authorization, token, the ID token's claims. */
    async codeFlow(client,extra={},options={}){
      const flow=await kit.authorize(client,extra,options);assert.ok(flow.params?.get('code'),'a code: '+JSON.stringify(flow.response));
      const token=await kit.token(client,flow.params.get('code'));assert.equal(token.status,200,JSON.stringify(token.body));
      return {...flow,token:token.body,idToken:token.body.id_token?await kit.verify(token.body.id_token):null};
    },
  };
  return kit;
}
function safeParams(response){try{return response.status===302||response.body?.view==='authorization_error'||response.body?.view==='form_post'?authorizationParams(response):null}catch{return null}}
export {authorizationParams,authorizationURL};

/** The scenario file's cases, the checks a run made, and the evidence it writes. */
export function evidence(cases,results,fingerprint,profileOf=()=>'complete'){
  const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
  return '<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+profileOf(c)+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>\n';
}
export function settleChecks(cases,checks){
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
}
