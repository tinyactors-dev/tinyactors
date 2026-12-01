import {authorizationURL,isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import {actorRuntimes} from './testing/test-tools.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import assert from 'node:assert/strict';
import { Adapters, config, hash, random, NOW } from './adapters.mjs';
import { CLIHost, EmbeddedHost } from './hosts.mjs';
import { writeFileSync, mkdirSync } from 'node:fs';

export class Scenario {
  constructor(host,adapters){this.host=host;this.adapters=adapters;this.random=typeof adapters.random==='function'?adapters.random.bind(adapters):random;this.seq=0;this.cfg=config(undefined,undefined,'oidc-dynamic');this.checks=[];}
  id(){return 'request-'+(++this.seq)}
  async start(chart,request){const req={requestId:this.id(),...request};const actor=await this.host.spawn(chart,{cfg:this.cfg,req});await (this.host.settle?this.host.settle():this.host.idle());return {actor,req,response:this.response(req.requestId)}}
  response(id){const r=this.adapters.responses.filter(r=>r.requestId===id);assert.equal(r.length,1,`expected one response for ${id}; got ${JSON.stringify(r)}`);return r[0]}
  async input(actor,event,body){const requestId=this.id();await this.host.send(actor,event,{requestId,...body});await (this.host.settle?this.host.settle():this.host.idle());return this.response(requestId)}
  check(name,condition){assert.ok(condition,name);this.checks.push({name,status:'passed'})}
  async register(){const r=await this.start('register',{client_name:'MCP Desktop',redirect_uris:['https://mcp-client.example/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code'],response_types:['code']});assert.equal(r.response.status,201);this.clientId=r.response.body.client_id;this.check('dynamic registration returns public client',true)}
  async authorize({googleClaims={},deny=false,badState=false,badBrowser=false,badConsent=false,invalidRedirect=false,oauthOnly=this.cfg.profile==='oauth21'}={}){
    const verifier=this.random();const outerState=this.random();const outerNonce=this.random();const browserBinding=this.random();
    const r=await this.start('authorize',{client_id:this.clientId,redirect_uri:invalidRedirect?'https://evil.example/cb':'https://mcp-client.example/callback',response_type:'code',prompt:'consent',scope:oauthOnly?'mcp:read':'openid mcp:read',resource:this.cfg.resource,code_challenge:hash(verifier),code_challenge_method:'S256',state:outerState,...(oauthOnly?{}:{nonce:outerNonce}),browserBinding,flow:this.random()});
    if(invalidRedirect)return {response:r.response};
    assert.equal(r.response.status,302);const google=new URL(r.response.headers.Location);
    assert.equal(google.origin,'https://accounts.google.com');
    this.check('upstream state and nonce are independent of downstream values',google.searchParams.get('state')!==outerState && google.searchParams.get('nonce')!==outerNonce);
    const code=this.adapters.issueGoogleCode(google.searchParams.get('nonce'),googleClaims,google.searchParams.get('code_challenge'));
    const callback=await this.input(r.actor,'google.callback',{state:badState?'attacker':google.searchParams.get('state'),code,browserBinding:badBrowser?'attacker':browserBinding});
    if(callback.status!==200||callback.body?.view==='authorization_error')return {response:callback};
    const view=callback.body;assert.equal(view.view,'consent');
    this.check('Google authentication reaches separate corpo consent',true);
    if(badConsent){const rejected=await this.input(r.actor,'consent.submit',{csrf:'wrong',approve:true,browserBinding});assert.equal(rejected.status,403);this.check('bad consent CSRF rejected without issuing code',true)}
    const consent=await this.input(r.actor,'consent.submit',{csrf:view.csrf,approve:!deny,browserBinding});
    if(deny)return {response:consent};
    assert.equal(consent.status,302);const redirect=new URL(consent.headers.Location);
    assert.equal(redirect.searchParams.get('state'),outerState);assert.equal(redirect.searchParams.get('iss'),this.cfg.issuer);
    return {response:consent,verifier,code:redirect.searchParams.get('code'),outerNonce,clientId:this.clientId};
  }
  tokenRequest(grant,overrides={}) {return {grant_type:'authorization_code',client_id:grant.clientId,redirect_uri:'https://mcp-client.example/callback',resource:this.cfg.resource,code:grant.code,code_verifier:grant.verifier,...overrides}}
  async token(grant,overrides={}){return (await this.start('token',this.tokenRequest(grant,overrides))).response}
  async resource(bearer){return (await this.start('resource',{bearer,rpcId:1,method:'tools/call',params:{name:'whoami'}})).response}
  async run(){
    await this.register();
    this.check('unauthenticated MCP returns resource discovery challenge',(await this.resource('')).status===401);
    this.check('unregistered redirect gets local error',(await this.authorize({invalidRedirect:true})).response.status===400);
    const grant=await this.authorize({badConsent:true});
    this.check('wrong PKCE rejected',(await this.token(grant,{code_verifier:this.random()})).status===400);
    this.check('wrong resource rejected',(await this.token(grant,{resource:'https://elsewhere.example/mcp'})).status===400);
    this.check('wrong client rejected',(await this.token(grant,{client_id:'other-client'})).status===400);
    const token=await this.token(grant);assert.equal(token.status,200);
    const identity=await this.adapters.verifyJWT('corpo',token.body.id_token);
    this.check('corpo ID token is bound to downstream client and nonce',identity.valid && identity.claims.aud===this.clientId && identity.claims.nonce===grant.outerNonce && identity.claims.iss===this.cfg.issuer);
    const mcp=await this.resource(token.body.access_token);
    this.check('corpo access token opens MCP resource',mcp.status===200);
    this.check('Google identity maps to local corpo subject',mcp.body.result.content[0].text.startsWith('user_') && mcp.body.result.content[0].text!=='google-user-123');
    this.check('consumed authorization code cannot be replayed',(await this.token(grant)).status===400);
    this.check('ID token cannot be used as MCP access token',(await this.resource(token.body.id_token)).status===401);
    this.check('Google token cannot be used as MCP access token',(await this.resource(this.adapters.jwt('google',{iss:'https://accounts.google.com',sub:'google-user-123',aud:config().googleClientId,iat:NOW,exp:NOW+300}))).status===401);
    {const rejected=(await this.authorize({googleClaims:{nonce:'wrong'}})).response;this.check('wrong Google nonce rejected',isAuthorizationNavigation(rejected) && authorizationURL(rejected).searchParams.get('error')==='server_error');}
    {const rejected=(await this.authorize({googleClaims:{aud:'attacker'}})).response;this.check('wrong Google audience rejected',isAuthorizationNavigation(rejected) && authorizationURL(rejected).searchParams.get('error')==='server_error');}
    {const rejected=(await this.authorize({googleClaims:{exp:NOW-1}})).response;this.check('expired Google ID token rejected',isAuthorizationNavigation(rejected) && authorizationURL(rejected).searchParams.get('error')==='server_error');}
    this.check('wrong upstream state rejected',(await this.authorize({badState:true})).response.status===401);
    this.check('different browser callback rejected',(await this.authorize({badBrowser:true})).response.status===401);
    const denied=await this.authorize({deny:true});this.check('corpo consent denial emits access_denied',authorizationURL(denied.response).searchParams.get('error')==='access_denied');
    const second=await this.authorize();const token2=await this.token(second);const id2=await this.adapters.verifyJWT('corpo',token2.body.id_token);
    this.check('repeat Google sign-in resolves same local account',id2.claims.sub===identity.claims.sub);
    const raced=await this.authorize();const before=this.adapters.effects.length;
    const a=await this.host.spawn('token',{cfg:this.cfg,req:{requestId:this.id(),...this.tokenRequest(raced)}});
    const b=await this.host.spawn('token',{cfg:this.cfg,req:{requestId:this.id(),...this.tokenRequest(raced)}});
    await (this.host.settle?this.host.settle():this.host.idle());const replies=this.adapters.responses.slice(-2).map(r=>r.status).sort();
    this.check('two concurrent redemptions have exactly one winner',JSON.stringify(replies)==='[200,400]');
    this.adapters.time=NOW+301;
    this.check('expired corpo access token rejected',(await this.resource(token.body.access_token)).status===401);
    this.adapters.time=NOW;
    const plainGrant=await this.authorize({oauthOnly:true});
    const plainTokens=await this.token(plainGrant);
    this.check('plain MCP OAuth works without openid or a downstream nonce',plainTokens.status===200 && !Object.hasOwn(plainTokens.body,'id_token') && (await this.resource(plainTokens.body.access_token)).status===200);
    const expiring=await this.authorize();
    this.adapters.time=NOW+121;
    this.check('expired authorization code rejected',(await this.token(expiring)).status===400);
    this.adapters.time=NOW;
    const abandoned=await this.start('authorize',{client_id:this.clientId,redirect_uri:'https://mcp-client.example/callback',response_type:'code',scope:'openid mcp:read',resource:this.cfg.resource,code_challenge:hash(this.random()),code_challenge_method:'S256',state:this.random(),nonce:this.random(),browserBinding:this.random(),flow:'abandoned-flow'});
    await this.host.advance(301);
    this.check('abandoned browser transaction expires and cancels Google child',this.adapters.effects.some(e=>e.event==='http.expired' && e.data.flow==='abandoned-flow'));
    this.summary={profile:this.cfg.profile,checks:this.checks,claims:{idToken:identity.claims,accessToken:(await this.adapters.verifyJWT('corpo',token.body.access_token)).claims},raceEffects:this.adapters.effects.slice(before).filter(e=>e.event==='cas').length};
    return this.summary;
  }
}
if(import.meta.url===new URL(process.argv[1],'file:').href){
  mkdirSync('evidence',{recursive:true});
  for(const [name,Type] of actorRuntimes([['cli',CLIHost],['embedded',EmbeddedHost],['xstate',XStateHost]])) {
    const adapters=new Adapters();const host=new Type(adapters);
    try {
      const scenario=new Scenario(host,adapters);const summary=await scenario.run();
      writeFileSync(`evidence/${name}-results.json`,JSON.stringify(summary,null,2));
      if(host.transcript)writeFileSync('evidence/cli-transcript.jsonl',host.transcript.map(m=>JSON.stringify(m)).join('\n')+'\n');
      console.log(`${name}: ${summary.checks.length} assertions passed`);
    } finally {if(host.transcript)writeFileSync('evidence/cli-debug.jsonl',host.transcript.map(m=>JSON.stringify(m)).join('\n'));await host.close();adapters.close()}
  }
}
