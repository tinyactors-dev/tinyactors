import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import {isAuthorizationNavigation} from './testing/authorization-navigation.mjs';
import assert from 'node:assert/strict';
import * as oauth from 'oauth4webapi';
import { startServer } from './server.mjs';
import { writeFileSync } from 'node:fs';
import { spawn } from 'node:child_process';
import http from 'node:http';
const app=await startServer({port:0,actorRuntime:process.env.TEST_ACTOR_RUNTIME || 'tinyactors',authorizationProfile:'oidc-dynamic'});let cookie='';const checks=[];
const ok=(name,condition)=>{assert.ok(condition,name);checks.push(name)};
const unsafe={[oauth.allowInsecureRequests]:true};
async function browse(url,options={}){const r=await fetch(url,{redirect:'manual',...options,headers:{...(cookie?{Cookie:cookie}:{}),...options.headers}});if(r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];return r}
try{
 for(const method of ['client_secret_basic','client_secret_post']) {
 const as=await oauth.processDiscoveryResponse(new URL(app.origin),await oauth.discoveryRequest(new URL(app.origin),unsafe));
 ok('oauth4webapi accepts discovered issuer and metadata',as.issuer===app.origin);
 const registration=await fetch(app.origin+'/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://rp.example/cb'],grant_types:['authorization_code','refresh_token'],token_endpoint_auth_method:method})}).then(r=>r.json());
 const client={client_id:registration.client_id,token_endpoint_auth_method:method};
 const clientAuth=(method==='client_secret_basic'?oauth.ClientSecretBasic:oauth.ClientSecretPost)(registration.client_secret);
 const verifier=oauth.generateRandomCodeVerifier(),challenge=await oauth.calculatePKCECodeChallenge(verifier),state=oauth.generateRandomState(),nonce=oauth.generateRandomNonce();
 const auth=new URL(as.authorization_endpoint);auth.search=new URLSearchParams({client_id:client.client_id,redirect_uri:'https://rp.example/cb',response_type:'code',scope:'openid mcp:read offline_access',resource:app.origin+'/mcp',code_challenge:challenge,code_challenge_method:'S256',state,nonce,prompt:'consent'});
 let r=await browse(auth);for(let redirects=0;redirects<3 && isAuthorizationNavigation(r);redirects++){const location=r.headers.get('location');assert.ok(location?.startsWith(app.origin),'expected local Google fixture redirect');r=await browse(location)}const html=await r.text();
 const flow=html.match(/name="flow" value="([^"]+)"/)[1],csrf=html.match(/name="csrf" value="([^"]+)"/)[1];
 r=await browse(app.origin+'/consent',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({flow,csrf,approve:'yes'})});
 const callback=oauth.validateAuthResponse(as,client,new URL(r.headers.get('location')),state);
 ok('oauth4webapi validates state and authorization issuer',callback.has('code'));
 const response=await oauth.authorizationCodeGrantRequest(as,client,clientAuth,callback,'https://rp.example/cb',verifier,{...unsafe,additionalParameters:{resource:app.origin+'/mcp'}});
 const tokens=await oauth.processAuthorizationCodeResponse(as,client,response,{expectedNonce:nonce,requireIdToken:true});
 await oauth.validateApplicationLevelSignature(as,response,unsafe);
 const claims=oauth.getValidatedIdTokenClaims(tokens);
 ok('oauth4webapi validates ID-token claims and JWKS signature',!!claims.sub && claims.nonce===nonce);
 const access=await oauth.validateJwtAccessToken(as,new Request(app.origin+'/mcp',{headers:{Authorization:'Bearer '+tokens.access_token}}),app.origin+'/mcp',unsafe);
 ok('oauth4webapi validates RFC 9068 access-token claims and signature',access.sub===claims.sub);
 const user=await oauth.processUserInfoResponse(as,client,claims.sub,await oauth.userInfoRequest(as,client,tokens.access_token,unsafe));
 ok('oauth4webapi validates UserInfo subject binding',user.sub===claims.sub);
 const userForm={method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({access_token:tokens.access_token})};
 const postUser=await fetch(app.origin+'/userinfo',userForm);
 ok('UserInfo accepts a form bearer token and preserves subject',postUser.status===200&&(await postUser.json()).sub===claims.sub);
 ok('UserInfo rejects combined header and form bearer tokens',(await fetch(app.origin+'/userinfo',{...userForm,headers:{...userForm.headers,Authorization:'Bearer '+tokens.access_token}})).status===400);
 ok('UserInfo rejects repeated form bearer tokens',(await fetch(app.origin+'/userinfo',{...userForm,body:userForm.body+'&access_token='+tokens.access_token})).status===400);
 ok('UserInfo rejects JSON bearer bodies',(await fetch(app.origin+'/userinfo',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({access_token:tokens.access_token})})).status===415);
 ok('UserInfo does not accept bearer tokens in query parameters',(await fetch(app.origin+'/userinfo?'+userForm.body)).status===401);
 ok('UserInfo accepts a header bearer on an empty POST',(await fetch(app.origin+'/userinfo',{method:'POST',headers:{Authorization:'Bearer '+tokens.access_token}})).status===200);
 const refreshed=await oauth.processRefreshTokenResponse(as,client,await oauth.refreshTokenGrantRequest(as,client,clientAuth,tokens.refresh_token,unsafe));
 ok('oauth4webapi accepts refresh token response',!!refreshed.refresh_token && refreshed.refresh_token!==tokens.refresh_token);
 // Run selected official MCP wire scenarios through a test-only bearer-injecting proxy.
 // This exercises the real resource chart; it does not certify the OAuth provider.
 const proxy=http.createServer(async(req,res)=>{const upstream=await fetch(app.origin+req.url,{method:req.method,headers:{...req.headers,host:new URL(app.origin).host,authorization:'Bearer '+refreshed.access_token},...(req.method==='POST'?{body:req,duplex:'half'}:{})});res.writeHead(upstream.status,Object.fromEntries(upstream.headers));res.end(Buffer.from(await upstream.arrayBuffer()))});
 await new Promise(r=>proxy.listen(0,'127.0.0.1',r));
 try{
  for(const scenario of (method==='client_secret_basic'?['server-initialize','ping','tools-list']:[])){
   const result=await new Promise(resolve=>{const p=spawn('node',['node_modules/@modelcontextprotocol/conformance/dist/index.js','server','--url',`http://127.0.0.1:${proxy.address().port}/mcp`,'--scenario',scenario,'--output-dir','evidence/mcp-external/'+scenario],{stdio:['ignore','pipe','pipe']});let output='';p.stdout.on('data',x=>output+=x);p.stderr.on('data',x=>output+=x);p.on('exit',code=>resolve({code,output}));});
   writeFileSync('evidence/mcp-'+scenario+'.txt',result.output);ok('official MCP suite: '+scenario,result.code===0);
  }
 }finally{await new Promise(r=>proxy.close(r))}
 }
 writeFileSync('evidence/independent-'+(process.env.TEST_ACTOR_RUNTIME || 'tinyactors')+'-results.json',JSON.stringify({status:'passed',profile:'oidc-dynamic',library:'oauth4webapi 3.8.9',mcpSuite:'0.1.16',checks},null,2));
 console.log(`independent: ${checks.length} interop checks passed`);
}finally{await app.close()}
