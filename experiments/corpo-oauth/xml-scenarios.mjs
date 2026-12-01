import {actorRuntimes} from './testing/test-tools.mjs';
import {sxmlPath} from './toolchain.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import { execFileSync } from 'node:child_process';
import { writeFileSync, readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { config } from './testing/scenario-config.mjs';
import { DeterministicAdapters as Adapters,NOW } from './testing/deterministic-adapters.mjs';
import { CLIHost,EmbeddedHost } from './hosts.mjs';
import { Scenario } from './exercise.mjs';
const root=fileURLToPath(new URL('.',import.meta.url));
export const sxml=sxmlPath();
execFileSync(sxml,['validate','--schema','schemas/scenarios.xsd','scenarios/oauth21.xml'],{cwd:root});
const cases=JSON.parse(execFileSync(sxml,['xquery','--context-item=scenarios/oauth21.xml','--method=json','queries/scenarios-json.xq'],{cwd:root,encoding:'utf8'}));
const get=(ctx,path)=>path.split('.').reduce((v,k)=>v?.[k],ctx);
const fingerprint=execFileSync('python3',['fingerprint.py'],{cwd:root,encoding:'utf8'}).trim();
const escape=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
const results=[];
for(const [engine,Type] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const adapters=new Adapters(),host=new Type(adapters),driver=new Scenario(host,adapters);
 try{for(const test of cases){let client=null,grant=null;
 driver.cfg=config(undefined,undefined,test.profile);
 if(test.fixture==='authorized-confidential'){const r=await driver.start('register',{redirect_uris:['https://mcp-client.example/callback']});client=r.response.body;driver.clientId=client.client_id;}
 else if(test.fixture!=='no-client')await driver.register();
 if(test.fixture.startsWith('authorized-')){grant=await driver.authorize({oauthOnly:test.fixture!=='authorized-oidc-public'});assert.ok(grant.code,'fixture authorization succeeded');}
 const ctx={grant,clientId:driver.clientId,cfg:driver.cfg,responses:{}};let count=0;
  for(const step of test.steps){let req;
   if(step.operation==='token'){req=driver.tokenRequest(grant);if(client)Object.assign(req,{client_secret:client.client_secret,authMethod:'client_secret_basic'});}
   else if(step.operation==='authorize')req={client_id:driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'mcp:read',resource:driver.cfg.resource,code_challenge:adapters.random(),code_challenge_method:'S256',prompt:'none',browserBinding:adapters.random(),flow:adapters.random()};
   else if(step.operation==='register')req={redirect_uris:['https://mcp-client.example/callback']};
   else if(step.operation==='resource')req={rpcId:1,method:'tools/call',params:{name:'whoami'}};
   else throw Error('Unsupported XML operation '+step.operation);
   for(const p of step.params){if(p.omit==='true')delete req[p.name];else {let v=p.ref?get(ctx,p.ref):p.type==='number'?Number(p.value):p.type==='json'?JSON.parse(p.value):p.value;if(v===undefined)throw Error('Unresolved XML reference: '+p.ref);if(p.transform){const parts=v.split('.');if(p.transform==='tamper-signature')parts[2]=(parts[2][0]==='A'?'B':'A')+parts[2].slice(1);else if(p.transform==='tamper-payload')parts[1]=Buffer.from(JSON.stringify({...JSON.parse(Buffer.from(parts[1],'base64url')),sub:'attacker'})).toString('base64url');else throw Error('Unknown transform');v=parts.join('.')}req[p.name]=v;}}
   const response=(await driver.start(step.operation,req)).response;ctx.responses[step.id]=response;
   for(const a of step.assertions){const actual=get(response,a.path);if(a.type==='location-present')assert.ok(new URL(response.headers.Location).searchParams.get(a.path),test.id+': '+a.path);else if(a.type==='location-param'){assert.equal(new URL(response.headers.Location).searchParams.get(a.path),a.equals,test.id+': '+a.path);}else if(a.type==='absent')assert.equal(actual,undefined,test.id+': '+a.path);else if(a.type==='present')assert.ok(actual!==undefined && actual!==null && actual!=='',test.id+': '+a.path);else assert.deepEqual(actual,a.type==='number'?Number(a.equals):a.equals,test.id+': '+step.id+'.'+a.path);count++;}
  }
  results.push({id:test.id,engine,profile:test.profile,status:'passed',assertions:count,claims:test.claims});
 }}finally{await host.close();adapters.close()}
}
const profiles=[...new Set(results.map(r=>r.profile))];
const xml=`<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="${profiles.length===1?profiles[0]:'mixed'}" generated="${new Date(NOW*1000).toISOString()}" fingerprint="${fingerprint}">${results.map(r=>`<t:result scenario="${r.id}" engine="${r.engine}" profile="${r.profile}" status="passed" assertions="${r.assertions}">${r.claims.map(h=>`<t:claim href="${escape(h)}"/>`).join('')}</t:result>`).join('')}</t:results>`;
writeFileSync(root+'evidence/xml-scenarios.xml',xml);console.log(`${results.length} XML scenarios passed; ${results.reduce((n,r)=>n+r.assertions,0)} assertions; evidence written as XML`);
