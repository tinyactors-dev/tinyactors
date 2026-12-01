import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {startServer} from './server.mjs';
import {hash} from './adapters.mjs';
import {sxmlPath} from './toolchain.mjs';

execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd','scenarios/browser-security.xml']);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/browser-security.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const runtime of ['tinyactors','xstate']){
 const app=await startServer({port:0,origin:'https://127.0.0.1:4443',actorRuntime:runtime,authorizationProfile:profile});
 const transport='http://127.0.0.1:'+app.server.address().port,jar={cookie:''},observed=[],checks=[],scope=profile==='oauth21'?'mcp:read':'openid mcp:read';let client,serial=0;
 const attack='<img src=x onerror=alert(1)><script>top.pwned=1</script>&"\'',state='state '+attack,redirect='https://rp.example/callback?stable=a%26b';
 const check=(name,value)=>{assert.ok(value,profile+' / '+runtime+': '+name);checks.push(name)};
 const website="https://client.example/about?item=one&item=two&quote=%22%3Cscript%3E&apostrophe='x'",escapedWebsite=website.replaceAll('&','&amp;').replaceAll("'",'&#39;');
 let websiteFetches=0;const perform=app.adapters.perform.bind(app.adapters);
 app.adapters.perform=async(type,event,data,session)=>{if(type==='urn:corpo:http'&&['http.fetch','http.document','http.request-object'].includes(event)&&data?.url!=='https://oauth2.googleapis.com/token'){websiteFetches++;throw Error('Consent presentation must not fetch the client website');}return perform(type,event,data,session)};
 async function request(path,options={},cookies=jar){
  const u=new URL(path,app.origin),r=await fetch(transport+u.pathname+u.search,{redirect:'manual',...options,headers:{...(cookies.cookie?{Cookie:cookies.cookie}:{}),...options.headers}}),text=await r.text();
  const setCookie=r.headers.get('set-cookie');if(setCookie)cookies.cookie=setCookie.split(';')[0];
  const result={status:r.status,headers:r.headers,text,body:r.headers.get('content-type')?.includes('application/json')?JSON.parse(text):null};observed.push({path:u.pathname,...result});return result;
 }
 const post=(path,fields,extra={},cookies=jar)=>request(path,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded',...extra},body:new URLSearchParams(fields)},cookies);
 async function authorize({mode,stateValue=state,patch={},cookies=jar}={}){
  const id='browser-'+(++serial),verifier=hash(id),parameters=new URLSearchParams({client_id:client.client_id,redirect_uri:redirect,response_type:'code',scope,code_challenge:hash(verifier),code_challenge_method:'S256',state:stateValue,prompt:'consent',...(profile==='oidc-dynamic'?{nonce:id}:{}),...(mode?{response_mode:mode}:{}),...patch});
  return{first:await request('/authorize?'+parameters,{},cookies),verifier,parameters};
 }
 async function consent(options={}){
  const grant=await authorize(options);let mock=null,page=grant.first;if(grant.first.status===302){mock=await request(grant.first.headers.get('location'));assert.equal(mock.status,302);page=await request(mock.headers.get('location'));}assert.equal(page.status,200);
  return{...grant,mock,page,flow:page.text.match(/name="flow" value="([^"]+)"/)[1],csrf:page.text.match(/name="csrf" value="([^"]+)"/)[1]};
 }
 try{
  const registered=await request('/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({client_name:attack,client_uri:website,redirect_uris:[redirect],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token']})});assert.equal(registered.status,201);client=registered.body;
  const cookie=registered.headers.get('set-cookie');
  check('HTTPS issuer uses a host-only Secure HttpOnly SameSite browser cookie',cookie.startsWith('__Host-corpo_browser=')&&/; Secure(?:;|$)/.test(cookie)&&/; HttpOnly(?:;|$)/.test(cookie)&&/; SameSite=Lax(?:;|$)/.test(cookie)&&/; Path=\/(?:;|$)/.test(cookie)&&!/(?:^|;)\s*Domain=/i.test(cookie));
  const grant=await consent();
  check('Untrusted client metadata is escaped in consent title and body',grant.page.text.includes('&lt;img')&&grant.page.text.includes('&lt;script')&&!grant.page.text.includes('<img')&&!grant.page.text.includes('<script>')&&grant.page.text.includes('&quot;')&&grant.page.text.includes('&#39;'));
  const websiteLinks=[...grant.page.text.matchAll(/<a\s+([^>]+)>([\s\S]*?)<\/a>/g)];
  const websiteLink=websiteLinks.find(link=>link[1].includes('href="'+escapedWebsite+'"'));
  check('Registered client website is a clickable escaped HTTPS link without a new tab',!!websiteLink&&websiteLink[2]===escapedWebsite&&!/\btarget=/.test(websiteLink[1])&&websiteLink[1].includes('rel="noreferrer"'));
  const wrongCsrf=await post('/consent',{flow:grant.flow,csrf:'wrong',approve:'yes'});
  check('Wrong consent CSRF receives 403 without a redirect',wrongCsrf.status===403&&wrongCsrf.body.error==='invalid_consent_binding'&&!wrongCsrf.headers.has('location'));
  const other={cookie:'__Host-corpo_browser=other-browser'};
  const wrongBrowser=await post('/consent',{flow:grant.flow,csrf:grant.csrf,approve:'yes'},{},other);
  check('Correct consent CSRF with another browser cookie is rejected',wrongBrowser.status===403&&wrongBrowser.body.error==='invalid_consent_binding'&&!wrongBrowser.headers.has('location'));
  const foreign=await post('/consent',{flow:grant.flow,csrf:grant.csrf,approve:'yes'},{Origin:'https://attacker.example'});
  check('Cross-origin consent submission is rejected before actor input',foreign.status===403&&foreign.body.error==='invalid_origin'&&!foreign.headers.has('location'));
  const accepted=await post('/consent',{flow:grant.flow,csrf:grant.csrf,approve:'yes'});assert.equal(accepted.status,302);
  const callback=new URL(accepted.headers.get('location'));
  check('Legitimate consent still succeeds after rejected attacks',callback.origin==='https://rp.example'&&callback.searchParams.get('state')===state&&!!callback.searchParams.get('code'));
  const replay=await post('/consent',{flow:grant.flow,csrf:grant.csrf,approve:'yes'});
  check('Completed consent cannot be replayed',replay.status===400&&replay.body.error==='unknown_or_expired_flow'&&!replay.headers.has('location'));
  const tokens=await post('/token',{grant_type:'authorization_code',client_id:client.client_id,redirect_uri:redirect,code:callback.searchParams.get('code'),code_verifier:grant.verifier});assert.equal(tokens.status,200);
  const cookieOnly=await request('/mcp',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({jsonrpc:'2.0',id:1,method:'ping'})});
  check('A browser cookie alone does not authorize the resource',cookieOnly.status===401&&cookieOnly.headers.get('www-authenticate')?.startsWith('Bearer '));
  check('Bearer tokens never appear in response cookies',observed.filter(r=>r.headers.has('set-cookie')).every(r=>![tokens.body.access_token,tokens.body.refresh_token].some(token=>r.headers.get('set-cookie').includes(token))));
  const form=await consent({mode:'form_post'}),formResponse=await post('/consent',{flow:form.flow,csrf:form.csrf,approve:'yes'});assert.equal(formResponse.status,200);
  check('Form-post output escapes attacker-controlled state attributes',formResponse.headers.get('content-type').startsWith('text/html')&&!formResponse.text.includes('<img')&&formResponse.text.includes('&lt;img')&&formResponse.text.includes('&quot;')&&formResponse.text.includes('&#39;'));
  check('Form-post output targets only the registered callback',formResponse.text.includes('action="https://rp.example/callback?stable=a%26b"')&&!formResponse.text.includes('action="https://attacker.example'));
  const noState=await request('/login/google/callback?state=not-issued&code=not-issued');
  check('Unissued Google callback state receives a local error',noState.status===400&&noState.body.error==='unknown_or_expired_state'&&!noState.headers.has('location'));
  const fresh={cookie:''},mismatch=await authorize({cookies:fresh}),upstream=await request(mismatch.first.headers.get('location'),{},fresh),otherCookie={cookie:'__Host-corpo_browser=another-browser'};
  const badCallback=await request(upstream.headers.get('location'),{},otherCookie);
  check('A Google callback from another browser fails authentication',badCallback.status===400&&badCallback.body?.error==='invalid_browser_binding'&&!badCallback.headers.has('location'));
  const invalid=await authorize({patch:{redirect_uri:'https://attacker.example/callback'}});
  check('An unregistered authorization callback never receives a redirect',invalid.first.status===400&&!invalid.first.headers.has('location')&&!invalid.first.text.includes('https://attacker.example'));
  const crossPost=await post('/authorize',{...Object.fromEntries(grant.parameters),password:'must-not-leak'},{Origin:'https://rp.example'},{cookie:''});
  check('POST authorization redirects with 303 rather than preserving credentials',crossPost.status===303&&!crossPost.headers.get('location').includes('must-not-leak')&&!crossPost.headers.get('location').includes('password='));
  const noClient=await request('/authorize?response_type=code&redirect_uri=https%3A%2F%2Fattacker.example%2Fcb');
  check('A missing client produces no redirect or form action',noClient.status===400&&!noClient.headers.has('location')&&!noClient.text.includes('<form'));
  const storedClient=(await app.adapters.perform('urn:corpo:store','get',{namespace:'clients',key:client.client_id},'client-website-inspection'))[1].value;
  for(const clientUri of ['https://127.0.0.1/private','https://[::1]/private','https://localhost/private','https://10.0.0.1/private',undefined,'JaVaScRiPt:alert(1)','data:text/html,<script>alert(1)</script>','http://client.example/about','/relative/about','https://client.example/about" onmouseover="alert(1)',{url:website}]){
   const value={...storedClient};if(clientUri===undefined)delete value.client_uri;else value.client_uri=clientUri;
   await app.adapters.perform('urn:corpo:store','put',{namespace:'clients',key:client.client_id,value},'client-website-fixture');
   const hidden=await consent();assert.equal(/<a\b/.test(hidden.page.text),false,'Absent or unsafe persisted client_uri must not create a link');
   assert.ok(!hidden.page.text.includes('onmouseover="alert(1)'));
   assert.equal((await post('/consent',{flow:hidden.flow,csrf:hidden.csrf,approve:'no'})).status,302);
  }
  await app.adapters.perform('urn:corpo:store','put',{namespace:'clients',key:client.client_id,value:storedClient},'client-website-fixture');
  check('Absent or unsafe persisted client websites never become clickable links',true);
  check('Consent display performs no request to the registered client website',websiteFetches===0);
  const originalClient=client,privacyURL="https://client.example/privacy?item=one&format=%22html%22&apostrophe='x'",escapedPrivacy=privacyURL.replaceAll('&','&amp;').replaceAll("'",'&#39;');
  const privacyRegistration=await request('/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({client_name:attack,policy_uri:privacyURL,redirect_uris:[redirect],token_endpoint_auth_method:'none'})});assert.equal(privacyRegistration.status,201);client=privacyRegistration.body;
  const privacyGrant=await consent();
  const privacyLinks=[...privacyGrant.page.text.matchAll(/<a\s+([^>]+)>([\s\S]*?)<\/a>/g)],privacyLink=privacyLinks.find(link=>link[1].includes('href="'+escapedPrivacy+'"'));
  check('Registered privacy policy is shown as an escaped same-tab HTTPS link',privacyGrant.page.text.includes('Privacy policy:')&&!!privacyLink&&privacyLink[2]===escapedPrivacy&&!/\btarget=/.test(privacyLink[1])&&privacyLink[1].includes('rel="noreferrer"'));
  assert.equal((await post('/consent',{flow:privacyGrant.flow,csrf:privacyGrant.csrf,approve:'no'})).status,302);
  const privacyRecord=(await app.adapters.perform('urn:corpo:store','get',{namespace:'clients',key:client.client_id},'privacy-policy-inspection'))[1].value;
  for(const policyUri of [undefined,'JaVaScRiPt:alert(1)','data:text/html,<script>alert(1)</script>','http://client.example/privacy','/relative/privacy','https://client.example/privacy" onmouseover="alert(1)',{url:privacyURL}]){
   const value={...privacyRecord};if(policyUri===undefined)delete value.policy_uri;else value.policy_uri=policyUri;
   await app.adapters.perform('urn:corpo:store','put',{namespace:'clients',key:client.client_id,value},'privacy-policy-fixture');
   const hidden=await consent();assert.equal(/<a\b/.test(hidden.page.text),false,'Absent or unsafe persisted policy_uri must not create a link');assert.ok(!hidden.page.text.includes('onmouseover="alert(1)'));
   assert.equal((await post('/consent',{flow:hidden.flow,csrf:hidden.csrf,approve:'no'})).status,302);
  }
  client=originalClient;
  check('Absent or unsafe persisted privacy policies never become clickable links',true);
  check('Displaying a client privacy policy performs no document fetch',websiteFetches===0);
  const termsURL="https://client.example/terms?contract=one&revision=two&quote=%22text%22&apostrophe='tos'",escapedDocument=url=>url.replaceAll('&','&amp;').replaceAll("'",'&#39;');
  const termsRegistration=await request('/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({client_name:attack,client_uri:website,policy_uri:privacyURL,tos_uri:termsURL,redirect_uris:[redirect],token_endpoint_auth_method:'none'})});assert.equal(termsRegistration.status,201);client=termsRegistration.body;
  const termsGrant=await consent(),documentLinks=[...termsGrant.page.text.matchAll(/<a\s+([^>]+)>([\s\S]*?)<\/a>/g)];
  const documents=[['Client website:',website],['Privacy policy:',privacyURL],['Terms of service:',termsURL]];
  check('Consent displays independently escaped website privacy and terms links together',documentLinks.length===3&&documents.every(([label,url])=>termsGrant.page.text.includes(label)&&documentLinks.some(link=>link[1].includes('href="'+escapedDocument(url)+'"')&&link[2]===escapedDocument(url)&&!/\btarget=/.test(link[1])&&link[1].includes('rel="noreferrer"'))));
  assert.equal((await post('/consent',{flow:termsGrant.flow,csrf:termsGrant.csrf,approve:'no'})).status,302);
  const termsRecord=(await app.adapters.perform('urn:corpo:store','get',{namespace:'clients',key:client.client_id},'client-terms-inspection'))[1].value;
  for(const termsUri of [undefined,'JaVaScRiPt:alert(1)','data:text/html,<script>alert(1)</script>','http://client.example/terms','/relative/terms','https://client.example/terms" onmouseover="alert(1)',{url:termsURL}]){
   const value={...termsRecord};if(termsUri===undefined)delete value.tos_uri;else value.tos_uri=termsUri;
   await app.adapters.perform('urn:corpo:store','put',{namespace:'clients',key:client.client_id,value},'client-terms-fixture');
   const hidden=await consent(),links=[...hidden.page.text.matchAll(/<a\s+([^>]+)>([\s\S]*?)<\/a>/g)];
   assert.equal(links.length,2,'Unsafe or absent terms must leave the website and privacy links intact');assert.equal(hidden.page.text.includes('Terms of service:'),false);assert.ok(!hidden.page.text.includes('onmouseover="alert(1)'));
   for(const url of [website,privacyURL])assert.ok(links.some(link=>link[1].includes('href="'+escapedDocument(url)+'"')&&link[2]===escapedDocument(url)));
   assert.equal((await post('/consent',{flow:hidden.flow,csrf:hidden.csrf,approve:'no'})).status,302);
  }
  client=originalClient;
  check('Absent or unsafe persisted terms never replace other consent document links',true);
  check('Displaying client terms performs no document fetch',websiteFetches===0);
  const pages=observed.filter(r=>['/authorize','/__mock/google','/login/google/callback','/consent'].includes(r.path));
  check('Authorization login callback consent and errors all forbid framing with CSP',pages.length>=15&&pages.every(r=>r.headers.get('content-security-policy')?.includes("frame-ancestors 'none'")&&r.headers.get('content-security-policy')?.includes("base-uri 'none'")));
  check('Authorization login callback consent and errors all send X-Frame-Options DENY',pages.every(r=>r.headers.get('x-frame-options')==='DENY'));
  check('Authorization pages forbid caching and referrer leakage',pages.every(r=>r.headers.get('cache-control')==='no-store')&&[grant.page,formResponse].every(r=>r.headers.get('referrer-policy')==='no-referrer'&&r.headers.get('x-content-type-options')==='nosniff'));
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged browser security check '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared browser security assertion '+name);
  results.push({profile,engine:runtime==='tinyactors'?'tinyactors-embedded':'xstate',checks});console.log(profile+' / '+runtime+': '+checks.length+' real HTTP browser security assertions passed');
 }finally{await app.close()}
}
const esc=v=>String(v).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/browser-security.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'" profile="shared">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+'</t:result>')).join('')+'</t:results>');
