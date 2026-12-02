import {actorRuntimes} from './testing/test-tools.mjs';
import {authorizationURL,isAuthorizationNavigation,startAfterSignIn} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import {mkdtempSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {Adapters,config,hash,random} from './adapters.mjs';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {Scenario} from './exercise.mjs';

for(const [name,Type] of actorRuntimes([['cli',CLIHost],['tinyactors',EmbeddedHost],['xstate',XStateHost]])){
 const directory=mkdtempSync(join(tmpdir(),'corpo-accounts-')),issuers=[];
 try{
  for(const [profile,origin] of [['oauth21','https://mcp.corpo.test'],['oidc-dynamic','https://oidc.corpo.test']]){
   const adapters=new Adapters({accountDatabase:join(directory,'accounts.sqlite'),keyDirectory:join(directory,'fixture-keys')}),host=new Type(adapters),driver=new Scenario(host,adapters);
   driver.cfg=config(origin,undefined,profile);
   issuers.push({profile,adapters,host,driver});
   await driver.register();
   const grant=await driver.authorize({oauthOnly:profile==='oauth21'}),response=await driver.token(grant);
   assert.equal(response.status,200,profile);
   const access=await adapters.verifyJWT('corpo',response.body.access_token);
   assert.equal(access.valid,true,profile);assert.equal(access.claims.iss,origin,profile);assert.equal(access.claims.aud,origin+'/mcp',profile);
   Object.assign(issuers.at(-1),{tokens:response.body,subject:access.claims.sub});
  }
  const [strict,oidc]=issuers;
  assert.equal(strict.tokens.id_token,undefined,'The strict OAuth issuer must not issue an ID token');
  assert.equal(strict.tokens.scope,'mcp:read','The strict OAuth issuer grants its MCP scope');
  const identity=await oidc.adapters.verifyJWT('corpo',oidc.tokens.id_token);
  assert.equal(identity.valid,true,'The separate OIDC issuer issues a verifiable ID token');
  assert.equal(identity.claims.iss,'https://oidc.corpo.test');
  assert.equal(identity.claims.aud,oidc.driver.clientId,'The OIDC identity token is bound to its own client');
  assert.equal(identity.claims.sub,oidc.subject,'OIDC ID and access token subjects match');
  assert.equal(oidc.subject,strict.subject,'Both issuers resolve the durable shared local account');

  // Its error goes back to the client after the sign-in (docs/PLAN.md decision 12).
  const forbidden=await startAfterSignIn(strict.driver,strict.adapters,{client_id:strict.driver.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'openid mcp:read',code_challenge:hash(random()),code_challenge_method:'S256',browserBinding:random(),flow:random()});
  assert.ok(isAuthorizationNavigation(forbidden.response));
  assert.equal(authorizationURL(forbidden.response).searchParams.get('error'),'invalid_scope','Strict authorization rejects OpenID scope');

  assert.equal((await oidc.adapters.verifyJWT('corpo',strict.tokens.access_token)).valid,true,'The first token remains cryptographically verifiable');
  assert.equal((await strict.adapters.verifyJWT('corpo',oidc.tokens.access_token)).valid,true,'The second token remains cryptographically verifiable');
  assert.equal((await oidc.driver.resource(strict.tokens.access_token)).status,401,'OIDC resource rejects a strict-issuer bearer token');
  assert.equal((await strict.driver.resource(oidc.tokens.access_token)).status,401,'Strict resource rejects an OIDC-issuer bearer token');
  assert.equal((await strict.driver.resource(strict.tokens.access_token)).status,200,'Strict token remains valid at its own resource');
  assert.equal((await oidc.driver.resource(oidc.tokens.access_token)).status,200,'OIDC token remains valid at its own resource');
  console.log(name+': durable shared account, explicit OAuth/OIDC issuance contracts and bidirectional issuer/resource isolation passed');
 }finally{
  for(const {host,adapters} of issuers.reverse()){await host.close();adapters.close()}
  rmSync(directory,{recursive:true,force:true});
 }
}
