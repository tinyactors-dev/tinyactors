import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {DeterministicAdapters,NOW} from './testing/deterministic-adapters.mjs';
import {config,Scenario} from './testing/scenario-config.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const [engine,Host] of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]]))for(const profile of ['oauth21','oidc-dynamic']){
 const a=new DeterministicAdapters(),h=new Host(a),d=new Scenario(h,a);d.cfg=config(undefined,undefined,profile);
 try{
  await a.perform('urn:corpo:store','put',{namespace:'families',key:'type-family',value:{revoked:false}},0);
  const claims={iss:d.cfg.issuer,aud:d.cfg.resource,sub:'type-user',client_id:'type-client',iat:NOW,exp:NOW+300,jti:'type-token',sid:'type-family',scope:'mcp:read'};
  for(const type of ['at+jwt','AT+JWT','At+JwT','application/at+jwt','APPLICATION/AT+JWT','Application/At+Jwt'])assert.equal((await d.resource(a.jwt('corpo',claims,type))).status,200,type);
  for(const type of ['JWT','application/jwt','oauth-authz-req+jwt','at+jwt;foo=bar','at+jwt ',' at+jwt','xat+jwt',null,42])assert.equal((await d.resource(a.jwt('corpo',claims,type))).status,401,String(type));
  for(const scenario of ['access-type-media-case','access-type-confusion'])results.push({scenario,engine,profile});
  console.log(engine+'/'+profile+': access-token media type cases passed');
 }finally{await h.close();a.close()}
}
assert.equal(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),fingerprint);
writeFileSync('evidence/access-token-type.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'">'+results.map(r=>'<t:result scenario="'+r.scenario+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed"/>').join('')+'</t:results>');
