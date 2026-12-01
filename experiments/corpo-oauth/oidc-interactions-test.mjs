import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters as Adapters,hash} from './testing/deterministic-adapters.mjs';
import {config,createTestEntropy,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';

import {sxmlPath} from './toolchain.mjs';
const sxml=sxmlPath();
execFileSync(sxml,['validate','--schema','schemas/oidc-interactions.xsd','scenarios/oidc-interactions.xml']);
const cases=JSON.parse(execFileSync(sxml,['xquery','--context-item=scenarios/oidc-interactions.xml','--method=json','queries/oidc-interactions-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
const get=(ctx,path)=>path.split('.').reduce((v,k)=>v?.[k],ctx);
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
function inspect(response){
 const p=isAuthorizationNavigation(response)?authorizationURL(response):null;
 return {...response,parameters:p?Object.fromEntries((p.hash?new URLSearchParams(p.hash.slice(1)):p.searchParams)):null,upstream:p?.origin==='https://accounts.google.com'?Object.fromEntries(p.searchParams):null};
}
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oidc-dynamic']){
 const random=createTestEntropy('oidc-interactions/'+engine+'/'+profile);
 const adapters=new Adapters(),host=new Host(adapters),driver=new Scenario(host,adapters);driver.cfg=config(undefined,undefined,profile);
 try{
  const registration=await driver.start('register',{redirect_uris:['https://rp.example/cb'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code'],default_acr_values:['0']});assert.equal(registration.response.status,201);
  const client=registration.response.body;
  function request(extra={}){return {client_id:client.client_id,redirect_uri:client.redirect_uris[0],response_type:'code',scope:'openid mcp:read',nonce:random(),state:random(),code_challenge:hash('v'.repeat(43)),code_challenge_method:'S256',browserBinding:random(),flow:random(),...extra};}
  async function login(start,req,sub='google-user-a',error){
   const url=authorizationURL(start.response);
   assert.equal(url.origin,'https://accounts.google.com');
   const payload={state:url.searchParams.get('state'),browserBinding:req.browserBinding};
   if(error)payload.error=error;else payload.code=adapters.issueGoogleCode(url.searchParams.get('nonce'),{sub},url.searchParams.get('code_challenge'),{authorization:url,authTimeAvailable:true});
   return driver.input(start.actor,'google.callback',payload);
  }
  async function fixtureUser(sub){
   const req=request({max_age:'600'}),start=await driver.start('authorize',req);let response=await login(start,req,sub);
   assert.equal(response.body.view,'consent');response=await driver.input(start.actor,'consent.submit',{browserBinding:req.browserBinding,csrf:response.body.csrf,approve:true});
   const code=authorizationURL(response).searchParams.get('code');assert.ok(code);
   const token=(await driver.start('token',{grant_type:'authorization_code',code,client_id:client.client_id,redirect_uri:client.redirect_uris[0],code_verifier:'v'.repeat(43)})).response;assert.equal(token.status,200);
   const identity=await adapters.verifyJWT('corpo',token.body.id_token);assert.equal(identity.valid,true);
   return {browser:req.browserBinding,hint:token.body.id_token,claims:identity.claims,subject:identity.claims.sub};
  }
  const owner=await fixtureUser('google-user-a'),other=await fixtureUser('google-user-b');
  const fragments=owner.hint.split('.');fragments[2]=(fragments[2][0]==='A'?'B':'A')+fragments[2].slice(1);
  const fixtures={owner,other,expiredHint:adapters.jwt('corpo',{...owner.claims,exp:driver.cfg.now-60}),foreignIssuer:adapters.jwt('corpo',{...owner.claims,iss:'https://foreign.example'}),foreignAudience:adapters.jwt('corpo',{...owner.claims,aud:'other-client'}),tamperedHint:fragments.join('.'),accessAsHint:adapters.jwt('corpo',{...owner.claims},'at+jwt')};
  for(const test of cases){let active=null,req=null,latest=null;const ctx={fixtures,responses:{}};let assertions=0;
   for(const step of test.steps){const values={};for(const p of step.params){values[p.name]=p.ref?get(ctx,p.ref):p.type==='json'?JSON.parse(p.value):p.value;if(p.omit==='true')values[p.name]=undefined;}
    if(step.operation==='authorize'){
     req=request({browserBinding:owner.browser,prompt:'none',...values});active=await driver.start('authorize',req);latest=active.response;
    }else if(step.operation==='authenticate'){
     assert.ok(active,'Missing active authorization');latest=await login({actor:active.actor,response:latest},req,values.subject||'google-user-a',values.error);
    }else if(step.operation==='consent'){
     assert.equal(latest.body?.view,'consent');latest=await driver.input(active.actor,'consent.submit',{browserBinding:req.browserBinding,csrf:latest.body.csrf,approve:values.approve!=='false'});
    }else throw Error('Unsupported interaction operation '+step.operation);
    const observed=inspect(latest);ctx.responses[step.name]=observed;
    if(observed.parameters?.code){const token=(await driver.start('token',{grant_type:'authorization_code',code:observed.parameters.code,client_id:client.client_id,redirect_uri:client.redirect_uris[0],code_verifier:'v'.repeat(43)})).response;assert.equal(token.status,200);observed.identity=(await adapters.verifyJWT('corpo',token.body.id_token)).claims;}
    for(const a of step.assertions){const actual=get(observed,a.path),expected=a.ref?get(ctx,a.ref):a.type==='number'?Number(a.equals):a.equals;const label=engine+'/'+profile+'/'+test.id+'/'+step.name+': '+a.path;if(a.type==='present')assert.ok(actual!==undefined&&actual!==null&&actual!=='',label);else if(a.type==='absent')assert.equal(actual,undefined,label);else assert.deepEqual(actual,expected,label);assertions++;}
   }
   results.push({id:test.id,engine,profile,assertions,claims:test.claims});
  }
  console.log(engine+'/'+profile+': '+cases.length+' XML OIDC interaction scenarios passed');
 }finally{await host.close();adapters.close();}
}
writeFileSync('evidence/oidc-interactions.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+r.assertions+'">'+r.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>').join('')+'</t:results>');
