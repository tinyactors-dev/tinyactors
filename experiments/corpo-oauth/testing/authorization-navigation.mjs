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
