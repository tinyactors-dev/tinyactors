import {writeFileSync} from 'node:fs';
const suite='https://127.0.0.1:8443',origin='https://127.0.0.1:9443';
const variant={server_metadata:'discovery',client_registration:'dynamic_client',response_type:process.env.OIDF_RESPONSE_TYPE||'code',client_auth_type:process.env.OIDF_CLIENT_AUTH||'client_secret_basic',response_mode:process.env.OIDF_RESPONSE_MODE||'default'};
const plan=process.env.OIDF_PLAN_ID;const test=process.argv[2]||'oidcc-ensure-request-with-valid-pkce-succeeds';
const r=await fetch(suite+'/api/runner?'+new URLSearchParams(plan?{test,plan}:{test,variant:JSON.stringify(variant)}),{method:'POST',headers:{'Content-Type':'application/json'},body:plan?undefined:JSON.stringify({description:'Corpo OIDC Dynamic fixture',server:{discoveryUrl:origin+'/.well-known/openid-configuration'},client:{client_name:'Official OIDF fixture',scope:'openid'}})});
if(!r.ok)throw Error('Create '+r.status+' '+await r.text());const created=await r.json();const id=created.id;console.log('Created',test,id);
const fixtureBuild=await fetch(origin+'/__fixture/build').then(r=>r.json());
const variantId=variant.client_auth_type+'-'+variant.response_type.replaceAll(' ','_')+'-'+variant.response_mode+'-'+fixtureBuild.actorRuntime;const engine=fixtureBuild.actorRuntime==='xstate'?'xstate':'tinyactors-embedded';
let cookie='';const visited=new Set();let info;
async function browse(url){let pendingResponse;for(let n=0;n<15;n++){
 if(![origin,new URL(suite).origin].includes(new URL(url).origin))throw Error('Unexpected test redirect origin');
 const r=pendingResponse||await fetch(url,{redirect:'manual',headers:cookie&&url.startsWith(origin)?{Cookie:cookie}:{}});pendingResponse=null;if(url.startsWith(origin)&&r.headers.has('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0];
 if(r.status>=300 && r.status<400){url=new URL(r.headers.get('location'),url).href;continue}
 const html=await r.text();const autoForm=html.match(/<form method="post" action="([^"]+)"/);if(autoForm&&!html.includes('name="flow"')){const decode=s=>s.replaceAll('&quot;','"').replaceAll('&#39;',"'").replaceAll('&lt;','<').replaceAll('&gt;','>').replaceAll('&amp;','&');const fields=[...html.matchAll(/<input type="hidden" name="([^"]+)" value="([^"]*)"/g)].map(m=>[decode(m[1]),decode(m[2])]);const action=decode(autoForm[1]);if(new URL(action).origin!==suite)throw Error('Unexpected form destination');const posted=await fetch(action,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(fields),redirect:'manual'});const target=posted.headers.get('location');if(target){url=new URL(target,action).href;continue}url=action;pendingResponse=posted;continue;}const implicit=html.match(/xhr\.open\('POST',\s*"([^"]+)"/);if(implicit){await fetch(implicit[1].replaceAll('\\/','/'),{method:'POST',headers:{'Content-Type':'text/plain'},body:new URL(url).hash});return}const flow=html.match(/name="flow" value="([^"]+)"/),csrf=html.match(/name="csrf" value="([^"]+)"/);
 if(flow&&csrf){const consent=await fetch(origin+'/consent',{method:'POST',redirect:'manual',headers:{'Content-Type':'application/x-www-form-urlencoded',Cookie:cookie},body:new URLSearchParams({flow:flow[1],csrf:csrf[1],approve:'yes'})});if(consent.headers.has('location'))url=consent.headers.get('location');else if(consent.status===200){url=origin+'/consent';pendingResponse=consent;}else throw Error('Consent failed '+consent.status);continue}
 if(url.startsWith(origin) && r.status>=400)console.log('Provider response',r.status,html);return;
 }throw Error('Redirect limit')}
for(let n=0;n<80;n++){
 info=await fetch(suite+'/api/runner/'+id).then(r=>r.json());
 const summary=await fetch(suite+'/api/info/'+id).then(r=>r.json());if(['FINISHED','INTERRUPTED'].includes(summary.status)){info={...info,...summary};break;}
 const urls=info.browser?.urls||[];
 for(const item of urls){const url=typeof item==='string'?item:item.url;if(url&&!visited.has(url)){visited.add(url);await browse(url)}}
 await new Promise(r=>setTimeout(r,250));
}
const log=await fetch(suite+'/api/log/'+id).then(r=>r.json());
writeFileSync('/tmp/oidf-last-log.json',JSON.stringify(log,null,2));writeFileSync('/tmp/oidf-last-state.json',JSON.stringify(info,null,2));
const findings=log.filter(e=>['FAILURE','WARNING'].includes(e.result)).map(e=>({condition:e.src,result:e.result,message:e.msg,requirements:e.requirements||[]}));const report={module:test,id,status:info.status||'HARNESS_INCOMPLETE',result:info.result||'NOT_COMPLETED',fingerprint:fixtureBuild.fingerprint,variant,findings,conditions:log.filter(e=>e.result).map(e=>({condition:e.src,result:e.result,message:e.msg,requirements:e.requirements||[]}))};writeFileSync('evidence/oidf-'+test+'-'+variantId+'.json',JSON.stringify(report,null,2));console.log(JSON.stringify({module:test,status:info.status,result:info.result,findings}));

const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/oidf-'+test+'-'+variantId+'.xml','<t:external-run xmlns:t="urn:corpo:tests" suite="OpenID Foundation 5.3.5" module="'+esc(test)+'" engine="'+engine+'" variant="'+variantId+'" status="'+report.status+'" result="'+report.result+'" fingerprint="'+report.fingerprint+'">'+report.conditions.map(c=>'<t:condition name="'+esc(c.condition)+'" result="'+esc(c.result)+'"><t:message>'+esc(c.message)+'</t:message>'+c.requirements.map(r=>'<t:requirement>'+esc(r)+'</t:requirement>').join('')+'</t:condition>').join('')+'</t:external-run>');
if(report.result!=='PASSED')process.exitCode=1;
