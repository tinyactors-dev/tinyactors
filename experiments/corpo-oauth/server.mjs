import http from 'node:http';
import {isIP} from 'node:net';
import {publicAddress} from './document-fetch.mjs';
import {createHash,timingSafeEqual} from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { Adapters, config, random } from './adapters.mjs';
import { compatibilityProfiles } from './compatibility-config.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import { EmbeddedHost } from './hosts.mjs';
import { createGateway, providerMetadata } from './gateway.mjs';
export { providerMetadata };

// The provider behind Node's HTTP server: the production processors (SQLite,
// HTTPS, signing keys) and the gateway (gateway.mjs) that routes each request.
export async function startServer({port=8787,origin,liveGoogle=false,database=':memory:',accountDatabase=null,keyDirectory=null,actorRuntime='tinyactors',inspectorKey=null,authorizationProfile='oauth21',fixtureAuthTimeAvailable=false,introspectionClientIds=[],mcpRedirectPolicy=true,registrationRequestsPerMinute=120,registrationConcurrentLimit=16,authenticationProcessorImpl=null,authenticationIssuer=null,googleIssuer='https://accounts.google.com',softwareStatementIssuers=[]}={}) {
  if(typeof mcpRedirectPolicy!=='boolean' || !Number.isSafeInteger(registrationRequestsPerMinute) || registrationRequestsPerMinute<1 || registrationRequestsPerMinute>100000 || !Number.isSafeInteger(registrationConcurrentLimit) || registrationConcurrentLimit<1 || registrationConcurrentLimit>10000)throw Error('Invalid registration admission policy');
  const customAuthentication=authenticationProcessorImpl!==null;
  if(customAuthentication&&(!authenticationProcessorImpl||typeof authenticationProcessorImpl.start!=='function'||typeof authenticationProcessorImpl.complete!=='function'))throw Error('Trusted authentication processor needs start and complete');
  const fixtureGoogle=!liveGoogle&&!customAuthentication;
  if(!['https://accounts.google.com','accounts.google.com'].includes(googleIssuer))throw Error('Unknown configured Google issuer');
  if(!['oauth21','oidc-dynamic','complete'].includes(authorizationProfile))throw Error('Unknown provider profile');
  const configuredOrigin=origin && new URL(origin);if(configuredOrigin&&fixtureGoogle&&!['127.0.0.1','localhost','[::1]'].includes(configuredOrigin.hostname))throw Error('Google fixture authentication is restricted to loopback issuers');if(liveGoogle&&!customAuthentication&&(!process.env.GOOGLE_CLIENT_ID||!process.env.GOOGLE_CLIENT_SECRET))throw Error('Live Google authentication requires configured credentials');if(configuredOrigin && (configuredOrigin.username || configuredOrigin.password || configuredOrigin.search || configuredOrigin.hash || configuredOrigin.pathname!=='/' || origin.endsWith('/')))throw Error('PUBLIC_ORIGIN must be an origin without credentials, path, query, fragment, or trailing slash');
  if(configuredOrigin && configuredOrigin.protocol!=='https:' && !(['127.0.0.1','localhost','[::1]'].includes(configuredOrigin.hostname)&&configuredOrigin.protocol==='http:'))throw Error('HTTPS is required for a non-loopback issuer');
  if(process.env.NODE_ENV==='production' && (fixtureGoogle || configuredOrigin?.protocol!=='https:' || database===':memory:' || !keyDirectory || (authorizationProfile==='oidc-dynamic'||authorizationProfile==='complete')&&!customAuthentication))throw Error('Production requires HTTPS, real authentication, durable database/keys and a freshness-capable processor for Dynamic OIDC');
  let publicOrigin=configuredOrigin?.origin || `http://127.0.0.1:${port}`;
  if(!Array.isArray(introspectionClientIds)||introspectionClientIds.some(id=>typeof id!=='string'||!id))throw Error('Introspection callers must be explicit client identifiers');
  const introspectionCallers=new Set(introspectionClientIds);
  if(inspectorKey && inspectorKey.length<32)throw Error('Inspector key must contain at least 32 characters');
  let host,server;
  const gateway=createGateway({origin:()=>publicOrigin,cfg:()=>cfg(),random,
    digest:text=>createHash('sha256').update(text).digest('hex'),
    privateAddress:name=>!!isIP(name)&&!publicAddress(name),
    allowedHosts:()=>['localhost:'+server.address().port,'127.0.0.1:'+server.address().port],
    inspectorKeyMatches:inspectorKey?supplied=>timingSafeEqual(createHash('sha256').update(supplied).digest(),createHash('sha256').update(inspectorKey).digest()):null,
    fixtureGoogle,registrationRequestsPerMinute,registrationConcurrentLimit,actorRuntime,authorizationProfile,log:message=>console.error(message)});
  const adapters=new Adapters({authenticationProcessor:authenticationProcessorImpl,record:false,database,accountDatabase,keyDirectory,liveGoogle,authTimeAvailable:fixtureAuthTimeAvailable,now:()=>Math.floor(Date.now()/1000),
    onFailure:event=>console.error(JSON.stringify({event:'oauth.io_failure',processor:event.type,operation:event.event,session:event.session})),
    ...gateway.hooks});
  if(!['tinyactors','xstate'].includes(actorRuntime))throw Error('Unknown actor runtime');
  host=new (actorRuntime==='xstate'?XStateHost:EmbeddedHost)(adapters,{realClock:true});
  const loadedProfiles=compatibilityProfiles();
  const cfg=()=>({...config(publicOrigin,Math.floor(Date.now()/1000),authorizationProfile),compatibilityProfiles:loadedProfiles,mcpRedirectPolicy,authenticationProcessor:customAuthentication?'urn:corpo:authentication':'google',authenticationIssuer:authenticationIssuer||publicOrigin,authenticationCallback:publicOrigin+'/login/authentication/callback',googleIssuer,introspectionClientIds:[...introspectionCallers],googleClientId:process.env.GOOGLE_CLIENT_ID || config().googleClientId,...(softwareStatementIssuers.length?{softwareStatementIssuers}:{})});
  gateway.attach({host,adapters});
  server=http.createServer({maxHeaderSize:32768,requestTimeout:15000,headersTimeout:10000,connectionsCheckingInterval:1000},gateway.handle);
  const maintenance=await host.spawn('maintenance',{cfg:cfg()});await host.settle({timeoutMs:15000});if(keyDirectory&&!adapters.signingKeys.persisted){await host.close();adapters.close();throw Error('Durable signing keys must initialize before the server accepts requests')}
  try{await new Promise((resolve,reject)=>{server.once('error',reject);server.listen(port,'127.0.0.1',()=>{server.off('error',reject);resolve()})})}catch(error){await host.close();adapters.close();throw error}
  if(!origin && port===0)publicOrigin=`http://127.0.0.1:${server.address().port}`;
  let closePromise;
  return {server,host,adapters,get origin(){return publicOrigin},authorizeIntrospection(clientId,allowed=true){if(typeof clientId!=='string'||!clientId)throw Error('A client identifier is required');if(allowed)introspectionCallers.add(clientId);else introspectionCallers.delete(clientId)},close(){return closePromise??=(async()=>{await gateway.close();if(server.listening)await new Promise(resolve=>{server.close(resolve);server.closeAllConnections()});await host.close();adapters.close()})()}};
}
if(process.argv[1]===fileURLToPath(import.meta.url)) {
  const liveGoogle=process.env.LIVE_GOOGLE==='1';
  const app=await startServer({authorizationProfile:process.env.AUTHORIZATION_PROFILE||'oauth21',port:Number(process.env.PORT || 8787),origin:process.env.PUBLIC_ORIGIN,liveGoogle,actorRuntime:process.env.ACTOR_RUNTIME || 'tinyactors',inspectorKey:process.env.INSPECTOR_KEY || null,database:process.env.DATABASE || 'corpo.sqlite',keyDirectory:'.keys'});
  console.log(`Listening on ${app.origin}; Google: ${liveGoogle?'LIVE':'LOCAL FIXTURE'}; ${process.env.ACTOR_RUNTIME || 'tinyactors'} host`);
  process.once('SIGINT',async()=>{await app.close();process.exit(0)});
}