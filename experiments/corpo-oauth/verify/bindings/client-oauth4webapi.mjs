// An independent OAuth client, written with oauth4webapi (panva), and its
// client-driver binding: the client the verifier is also run against, to show
// the verifier judges any client, not only this project's charts.
//
// The client is a small confidential web application, written the way the
// library's documentation shows: discovery (RFC 8414), dynamic registration
// (RFC 7591, client_secret_basic), the authorization code grant with PKCE
// (S256) and state, the resource indicator (RFC 8707), validateAuthResponse
// (state, iss of RFC 9207), the code exchange, calls with the access token in
// the Authorization header (protectedResourceRequest), one refresh when a call
// is refused with invalid_token, and revocation of the refresh token at
// sign-out. Its own decisions, beyond the library's: it requires S256 among
// the metadata's code_challenge_methods_supported and a Bearer token_type.
//
// It reaches the verifier over real HTTPS (networkFetch: the host names of the
// listeners routed to them, the test CA as the only trust anchor); its user
// agent follows the authorization server's redirects until one comes to the
// application's redirect URI, which it hands to the application.
import * as oauth from 'oauth4webapi';
import {networkFetch} from '../client-probes.mjs';

const REDIRECT='https://o4w-app.client.test/callback';

export async function createBinding({role,target=null,listeners,pki}) {
  if(role!=='oauth-client')throw Error('The oauth4webapi client is an oauth-client');
  const send=networkFetch(listeners,{ca:pki.ca,verify:true});
  // oauth4webapi's fetch: a Response from a request over the routed network.
  const fetcher=async(url,options={})=>{
    const headers={};new Headers(options.headers||{}).forEach((v,k)=>{headers[k]=v});
    const body=options.body===undefined||options.body===null?'':String(options.body);
    const reply=await send(String(url),{method:options.method||'GET',headers,body});
    return new Response(reply.status===204||reply.status===304?null:reply.body,{status:reply.status,headers:reply.headers});
  };
  const io={[oauth.customFetch]:fetcher};
  let session=null,action='';
  const reported=(ok,report)=>['client-driver.reported',{action,ok,report}];
  const failure=(error,extra={})=>reported(false,{status:0,body:null,error:String(error?.code?error.code+': ':'')+String(error?.message||error).slice(0,300),...extra});

  async function signIn({issuer,resource,scope='mcp:read'}) {
    const issuerURL=new URL(issuer);
    const as=await oauth.processDiscoveryResponse(issuerURL,await oauth.discoveryRequest(issuerURL,io));
    if(!as.code_challenge_methods_supported?.includes('S256'))throw Error('The authorization server does not offer S256');
    const registered=await oauth.processDynamicClientRegistrationResponse(await oauth.dynamicClientRegistrationRequest(as,{redirect_uris:[REDIRECT],grant_types:['authorization_code','refresh_token'],response_types:['code'],token_endpoint_auth_method:'client_secret_basic',client_name:'oauth4webapi verifier client'},io));
    const client={client_id:registered.client_id},auth=oauth.ClientSecretBasic(registered.client_secret);
    const verifier=oauth.generateRandomCodeVerifier(),challenge=await oauth.calculatePKCECodeChallenge(verifier),state=oauth.generateRandomState();
    const url=new URL(as.authorization_endpoint);
    url.search=new URLSearchParams({client_id:client.client_id,redirect_uri:REDIRECT,response_type:'code',scope,state,code_challenge:challenge,code_challenge_method:'S256',resource}).toString();
    session={as,client,auth,resource,tokens:null};
    // The person's user agent: redirects followed until one reaches the application.
    let next=url.href;
    for(let hops=0;hops<10&&!next.startsWith(REDIRECT);hops++){
      const page=await send(next,{method:'GET'});
      const location=page.headers.location;
      if(!(page.status>=300&&page.status<400)||!location)return reported(false,{status:page.status,url:next,body:page.body.slice(0,300)});
      next=new URL(location,next).href;
    }
    const params=oauth.validateAuthResponse(as,client,new URL(next),state);
    const response=await oauth.authorizationCodeGrantRequest(as,client,auth,params,REDIRECT,verifier,{...io,additionalParameters:{resource}});
    const tokens=await oauth.processAuthorizationCodeResponse(as,client,response);
    if(String(tokens.token_type).toLowerCase()!=='bearer')throw Error('The token type '+tokens.token_type+' is not Bearer');
    session.tokens=tokens;
    return reported(true,{status:200,url:next,body:{signedIn:true,issuer:as.issuer,scope:tokens.scope}});
  }
  async function call({tool='whoami'}) {
    const request=()=>oauth.protectedResourceRequest(session.tokens.access_token,'POST',new URL(session.resource),new Headers({'content-type':'application/json'}),JSON.stringify({jsonrpc:'2.0',id:1,method:'tools/call',params:{name:tool}}),io);
    // oauth4webapi throws a WWWAuthenticateChallengeError for a response with a challenge.
    const attempt=()=>request().catch(error=>{if(error?.code===oauth.WWW_AUTHENTICATE_CHALLENGE)return error.response;throw error});
    let response=await attempt();
    if(response.status===401&&session.tokens.refresh_token){
      const refreshed=await oauth.processRefreshTokenResponse(session.as,session.client,await oauth.refreshTokenGrantRequest(session.as,session.client,session.auth,session.tokens.refresh_token,{...io,additionalParameters:{resource:session.resource}}));
      session.tokens={...session.tokens,...refreshed};
      response=await attempt();
    }
    const text=await response.text();let body;try{body=JSON.parse(text)}catch{body=text.slice(0,300)}
    return reported(response.status===200,{status:response.status,url:session.resource,body});
  }
  async function logOut() {
    const token=session.tokens.refresh_token||session.tokens.access_token;
    await oauth.processRevocationResponse(await oauth.revocationRequest(session.as,session.client,session.auth,token,{...io,additionalParameters:{token_type_hint:session.tokens.refresh_token?'refresh_token':'access_token'}}));
    session.tokens=null;
    return reported(true,{status:200,url:'',body:{signedIn:false}});
  }
  async function perform(event,command) {
    if(event!=='client-driver.command')throw Error('client-driver: unknown request '+event);
    action=command.action;const data=command.parameters||{};
    try{
      if(action==='start-flow'){session=null;return await signIn(data)}
      if(!session?.tokens)return reported(false,{status:0,url:'',body:null,error:'Not signed in'});
      if(action==='call-resource')return await call(data);
      if(action==='log-out')return await logOut();
      return reported(false,{status:0,url:'',body:null,error:'This client offers no '+action+' of its own'});
    }catch(error){return failure(error)}
  }
  return {perform,close(){}};
}
