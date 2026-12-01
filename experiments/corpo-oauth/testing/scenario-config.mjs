// Test-only actor driver. No production processor imports or ambient entropy.
import assert from 'node:assert/strict';
import {authorizationProfile} from '../profile-config.mjs';
import {NOW,hash} from './deterministic-adapters.mjs';
export function config(origin='https://corpo.dev',now=NOW,profile='oauth21'){
 const features=authorizationProfile(profile);
 return{profile,features,issuer:origin,resource:origin+'/mcp',resourceMetadata:origin+'/.well-known/oauth-protected-resource/mcp',scopes:features.scopes.join(' '),mcpVersion:'2025-11-25',googleClientId:'corpo-google-client.apps.googleusercontent.com',googleAuthorization:'https://accounts.google.com/o/oauth2/v2/auth',googleToken:'https://oauth2.googleapis.com/token',googleCallback:origin+'/login/google/callback',now};
}
export function createTestEntropy(seed){let counter=0;return()=>hash(seed+'/'+(++counter));}
export class Scenario{
 constructor(host,adapters){this.host=host;this.adapters=adapters;this.seq=0;this.cfg=config(undefined,undefined,'oidc-dynamic');}
 id(){return'request-'+(++this.seq);}
 response(id){const matches=this.adapters.responses.filter(r=>r.requestId===id);assert.equal(matches.length,1,'one correlated response for '+id);return matches[0];}
 async start(chart,request){const req={requestId:this.id(),...request};const actor=await this.host.spawn(chart,{cfg:this.cfg,req});await (this.host.settle?this.host.settle():this.host.idle());return{actor,req,response:this.response(req.requestId)};}
 async input(actor,event,body){const requestId=this.id();await this.host.send(actor,event,{requestId,...body});await (this.host.settle?this.host.settle():this.host.idle());return this.response(requestId);}
 async resource(bearer){return(await this.start('resource',{bearer,rpcId:1,method:'tools/call',params:{name:'whoami'}})).response;}
}
