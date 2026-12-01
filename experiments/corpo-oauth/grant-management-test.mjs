import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {writeFileSync} from 'node:fs';
import {execFileSync} from 'node:child_process';
import {DeterministicAdapters,NOW} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters(),h=new Host(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);
 const put=(namespace,key,value)=>a.perform('urn:corpo:store','put',{namespace,key,value},'owner-fixture');
 const get=async(namespace,key)=>(await a.perform('urn:corpo:store','get',{namespace,key},'owner-inspect'))[1].value;
 const call=async(operation,extra={})=>(await d.start('grant-management',{operation,browserBinding:'owner-browser',flow:'owner-flow',...extra})).response;
 try{
  await put('sessions','owner-browser',{id:'owner-epoch',subject:'owner',expires:NOW+3600});
  await put('families','owned',{subject:'owner',client_id:'app',resource:d.cfg.resource,scope:'mcp:read',revoked:false,created_at:NOW,expires:NOW+3600});
  await put('families','foreign',{subject:'someone-else',client_id:'private-app',resource:d.cfg.resource,scope:'mcp:read',revoked:false,expires:NOW+3600});
  await put('consents','owner|app|'+d.cfg.resource,{scope:'mcp:read'});
  const claims={iss:d.cfg.issuer,aud:d.cfg.resource,sub:'owner',client_id:'app',scope:'mcp:read',iat:NOW,exp:NOW+300,jti:'owner-token',sid:'owned'};
  const access=a.jwt('corpo',claims,'at+jwt');assert.equal((await d.resource(access)).status,200);
  const listed=await call('list');assert.equal(listed.status,200);assert.equal(listed.body.view,'grants');assert.equal(listed.body.grants.length,1);assert.equal(listed.body.grants[0].id,'owned');assert.equal(typeof listed.body.csrf,'string');
  assert.equal((await call('revoke',{family:'owned',csrf:'wrong'})).status,403);assert.equal((await get('families','owned')).revoked,false);
  assert.equal((await call('revoke',{family:'foreign',csrf:listed.body.csrf})).status,403);assert.equal((await get('families','foreign')).revoked,false);
  const revoked=await call('revoke',{family:'owned',csrf:listed.body.csrf});assert.equal(revoked.status,303);assert.equal(revoked.headers.Location,'/grants');assert.equal((await get('families','owned')).revoked,true);assert.equal((await get('consents','owner|app|'+d.cfg.resource)).scope,'');assert.equal((await d.resource(access)).status,401);
  const repeated=await call('revoke',{family:'owned',csrf:listed.body.csrf});assert.equal(repeated.status,303,'Owner revocation is idempotent');
  const current=await call('list');assert.equal(current.body.grants.length,0);
  assert.equal((await call('logout',{csrf:'wrong'})).status,403);assert.equal((await get('sessions','owner-browser')).expires,NOW+3600);
  assert.equal((await call('logout',{csrf:current.body.csrf})).status,303);assert.equal((await get('sessions','owner-browser')).expires,0);
  assert.equal((await call('revoke',{family:'foreign',csrf:current.body.csrf})).status,401,'Expired owner session cannot mutate a grant');
  await put('sessions','owner-browser',{id:'new-epoch',subject:'owner',expires:NOW+3600});
  for(let i=0;i<3;i++)await put('families','page-'+i,{subject:'owner',revoked:false,client_id:'page-app',resource:d.cfg.resource,scope:'mcp:read',expires:NOW+3600});
  const page=(await a.perform('urn:corpo:store','list',{namespace:'families',subject:'owner',limit:1,cursor:''},'owner-pagination'))[1];assert.equal(page.items.length,1);assert.equal(page.truncated,true);assert.ok(page.nextCursor);assert.ok(page.items.every(x=>x.value.subject==='owner'));
  const next=(await a.perform('urn:corpo:store','list',{namespace:'families',subject:'owner',limit:1,cursor:page.nextCursor},'owner-pagination'))[1];assert.equal(next.items.length,1);assert.notEqual(next.items[0].key,page.items[0].key);
  results.push({engine,profile});console.log(engine+'/'+profile+': owner isolation, CSRF, approval revocation, logout and pagination passed');
 }finally{await h.close();a.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/grant-management.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="owner-grant-management" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
