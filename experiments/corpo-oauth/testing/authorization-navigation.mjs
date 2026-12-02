// Test-browser navigation: manually continuing an authorization error is a
// deliberate user action. This helper does not rewrite recorded HTTP effects or
// hide automatic redirects; direct safety tests inspect the original response.
import assert from 'node:assert/strict';
function manual(response){
 if(response.body?.view!=='authorization_error')return false;
 const body=response.body;assert.equal(response.status,200);assert.equal(body.manual,true);assert.equal(response.headers?.Location,undefined);
 assert.equal(typeof body.fields?.error,'string');for(const key of ['code','access_token','refresh_token','id_token'])assert.equal(Object.hasOwn(body.fields,key),false);
 assert.ok([body.action+'#',body.action+(body.action.includes('?')?'&':'?')].some(prefix=>body.continueUri.startsWith(prefix)));
 // '#_' is the fragment guard (RFC 9700 4.11.2), not a fragment-mode response.
 const url=new URL(body.continueUri),params=url.hash&&url.hash!=='#_'?new URLSearchParams(url.hash.slice(1)):url.searchParams;
 for(const [name,value]of Object.entries(body.fields)){assert.equal(params.getAll(name).length,1);assert.equal(params.get(name),String(value));}
 return true;
}
export function isAuthorizationNavigation(response){return response.status===302||manual(response);}
export function authorizationURL(response){if(manual(response))return new URL(response.body.continueUri);return new URL(response.headers.Location);}
export function authorizationParams(response){if(response.body?.view==='form_post'||manual(response))return new URLSearchParams(response.body.fields);const url=authorizationURL(response);return url.hash&&url.hash!=='#_'?new URLSearchParams(url.hash.slice(1)):url.searchParams;}
// docs/PLAN.md decision 12: an erroneous request of a known client goes to the
// sign-in first (OAuth 2.1 7.12.2), and its error back to the client after it.
// Given a started authorize flow ({response, actor}) and its request, completes
// the sign-in the response asks for (the Google fixture, or a trusted
// authentication processor) and returns the response after it; a response that
// asks for no sign-in is returned as it is. The sign-in's response is checked:
// it is never a redirect to the client's redirect URI.
export async function signInFirst(driver,adapters,started,request=started.req){
 const response=started.response,location=response.headers?.Location;
 const assertNotClient=()=>{if(typeof location==='string'&&request.redirect_uri)assert.ok(!location.startsWith(request.redirect_uri),'redirected to the client before the user signed in: '+location);};
 if(response.status===302&&typeof location==='string'&&location.startsWith(driver.cfg.googleAuthorization)){
  assertNotClient();
  const upstream=new URL(location),code=adapters.issueGoogleCode(upstream.searchParams.get('nonce'),{},upstream.searchParams.get('code_challenge'),{authorization:upstream});
  return driver.input(started.actor,'google.callback',{state:upstream.searchParams.get('state'),code,browserBinding:request.browserBinding});
 }
 if(response.body?.view==='authentication_redirect'){
  assertNotClient();
  return driver.input(started.actor,'authentication.callback',{state:response.body.state,browserBinding:request.browserBinding,code:adapters.issueAuthenticationCode(response.body.state)});
 }
 return response;
}
/** driver.start('authorize', request), then signInFirst: the response after the sign-in. */
export async function authorizeAfterSignIn(driver,adapters,request){return signInFirst(driver,adapters,await driver.start('authorize',request),request);}
/** As driver.start('authorize', request), with response the one after the sign-in
    (and before, the one the request itself got). */
export async function startAfterSignIn(driver,adapters,request){const started=await driver.start('authorize',request);return{...started,before:started.response,response:await signInFirst(driver,adapters,started,request)};}
