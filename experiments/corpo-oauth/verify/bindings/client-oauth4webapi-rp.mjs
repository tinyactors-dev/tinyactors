// An independent OpenID relying party, written with oauth4webapi (panva), and
// its client-driver binding: the relying party the verifier's OpenID Provider
// counterparty (verify/charts/client-rp.scxml) is also run against.
//
// It is written the way the library's documentation shows for the
// Authorization Code Flow: the issuer configured out of band (the library has
// no WebFinger), discovery of its configuration (OIDC Discovery 4), dynamic
// registration (a public client, PKCE), an authentication request with state,
// nonce and S256, validateAuthResponse (state, iss), the code exchange,
// processAuthorizationCodeResponse with the nonce expected and an ID token
// required (iss, aud, azp, exp, iat, nonce), then UserInfo
// (processUserInfoResponse, which checks its sub against the ID token's). A
// signed UserInfo response is checked with validateApplicationLevelSignature.
// It reaches the verifier over real HTTPS (networkFetch, the test CA).
import * as oauth from 'oauth4webapi';
import {networkFetch} from '../client-probes.mjs';

const REDIRECT='https://o4w-rp.client.test/callback';

export async function createBinding({role,listeners,pki}) {
  if(role!=='relying-party')throw Error('The oauth4webapi relying party is a relying-party');
  const send=networkFetch(listeners,{ca:pki.ca,verify:true});
  const fetcher=async(url,options={})=>{
    const headers={};new Headers(options.headers||{}).forEach((v,k)=>{headers[k]=v});
    const body=options.body===undefined||options.body===null?'':String(options.body);
    const reply=await send(String(url),{method:options.method||'GET',headers,body});
    return new Response(reply.status===204||reply.status===304?null:reply.body,{status:reply.status,headers:reply.headers});
  };
  const io={[oauth.customFetch]:fetcher};
  let action='';
  const reported=(ok,report)=>['client-driver.reported',{action,ok,report}];

  async function signIn({issuer,responseType='code',identifier}) {
    if(identifier||!issuer)return reported(false,{status:0,body:null,error:'This relying party knows its issuer out of band: it has no issuer discovery'});
    if(responseType!=='code')return reported(false,{status:0,body:null,error:'This relying party uses the code flow only'});
    const issuerURL=new URL(issuer);
    const as=await oauth.processDiscoveryResponse(issuerURL,await oauth.discoveryRequest(issuerURL,{...io,algorithm:'oidc'}));
    const registered=await oauth.processDynamicClientRegistrationResponse(await oauth.dynamicClientRegistrationRequest(as,{redirect_uris:[REDIRECT],grant_types:['authorization_code'],response_types:['code'],token_endpoint_auth_method:'none',client_name:'oauth4webapi verifier relying party'},io));
    const client={client_id:registered.client_id},auth=oauth.None();
    const verifier=oauth.generateRandomCodeVerifier(),challenge=await oauth.calculatePKCECodeChallenge(verifier),state=oauth.generateRandomState(),nonce=oauth.generateRandomNonce();
    const url=new URL(as.authorization_endpoint);
    url.search=new URLSearchParams({client_id:client.client_id,redirect_uri:REDIRECT,response_type:'code',scope:'openid profile email',state,nonce,code_challenge:challenge,code_challenge_method:'S256'}).toString();
    let next=url.href;
    for(let hops=0;hops<10&&!next.startsWith(REDIRECT);hops++){
      const page=await send(next,{method:'GET'});
      const location=page.headers.location;
      if(!(page.status>=300&&page.status<400)||!location)return reported(false,{status:page.status,url:next,body:page.body.slice(0,300)});
      next=new URL(location,next).href;
    }
    const params=oauth.validateAuthResponse(as,client,new URL(next),state);
    const response=await oauth.authorizationCodeGrantRequest(as,client,auth,params,REDIRECT,verifier,io);
    const tokens=await oauth.processAuthorizationCodeResponse(as,client,response,{expectedNonce:nonce,requireIdToken:true});
    const claims=oauth.getValidatedIdTokenClaims(tokens);
    const userinfoResponse=await oauth.userInfoRequest(as,client,tokens.access_token,io);
    const signedUserInfo=/application\/jwt/.test(userinfoResponse.headers.get('content-type')||'');
    const info=await oauth.processUserInfoResponse(as,client,claims.sub,userinfoResponse);
    // A signed response: its signature checked with the provider's keys, after processing (the library's order).
    if(signedUserInfo)await oauth.validateApplicationLevelSignature(as,userinfoResponse,io);
    return reported(true,{status:200,url:next,body:{signedIn:true,sub:claims.sub,name:info.name??null}});
  }
  async function perform(event,command) {
    if(event!=='client-driver.command')throw Error('client-driver: unknown request '+event);
    action=command.action;
    try{
      if(action==='start-flow')return await signIn(command.parameters||{});
      return reported(false,{status:0,url:'',body:null,error:'This relying party offers no '+action+' of its own'});
    }catch(error){return reported(false,{status:0,body:null,error:String(error?.code?error.code+': ':'')+String(error?.message||error).slice(0,300)})}
  }
  return {perform,close(){}};
}
