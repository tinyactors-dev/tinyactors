import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {writeFileSync} from 'node:fs';
import {createHmac} from 'node:crypto';
import {CLIHost,EmbeddedHost} from './hosts.mjs';
import {XStateHost} from './xstate-runtime.mjs';
import {DeterministicAdapters,NOW,b64} from './testing/deterministic-adapters.mjs';
import {Scenario,config} from './testing/scenario-config.mjs';
import {sxmlPath} from './toolchain.mjs';

execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd','scenarios/resource-policy.xml']);
const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=scenarios/resource-policy.xml','--method=json','queries/features-json.xq'],{encoding:'utf8'}));
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim(),results=[];
for(const profile of ['oauth21','oidc-dynamic'])for(const[engine,Type]of actorRuntimes([['tinyactors-cli',CLIHost],['tinyactors-embedded',EmbeddedHost],['xstate',XStateHost]])){
 const a=new DeterministicAdapters({seed:'resource-policy/'+profile}),host=new Type(a),driver=new Scenario(host,a);driver.cfg=config(undefined,undefined,profile);
 const checks=[];const check=(name,value)=>{assert.ok(value,profile+' / '+engine+' / '+name);checks.push(name)};
 const call=bearer=>driver.resource(bearer),issue=(patch={},typ='at+jwt')=>a.jwt('corpo',{iss:driver.cfg.issuer,aud:driver.cfg.resource,sub:'subject-1',client_id:'client-1',jti:'token-1',sid:'family-1',iat:NOW,exp:NOW+300,scope:'mcp:read',...patch},typ);
 const invalid=r=>r.status===401&&r.body.error==='invalid_token'&&r.headers['WWW-Authenticate'].includes('error="invalid_token"');
 try{
  const baselinePerform=a.perform.bind(a);let clockRequests=0,withoutClock;
  a.perform=async(type,event,data,session)=>{if(type==='urn:corpo:clock'){clockRequests++;throw Error('Clock must not be consulted for absent credentials');}return baselinePerform(type,event,data,session)};
  try{withoutClock=[await call(undefined),await call('')];}finally{a.perform=baselinePerform;}
  check('Unauthenticated resource requests do not depend on the clock',clockRequests===0&&withoutClock.every(response=>response.status===401&&!Object.hasOwn(response.body,'error')&&!response.headers['WWW-Authenticate'].includes('error=')));
  await a.perform('urn:corpo:store','put',{namespace:'families',key:'family-1',value:{revoked:false}},0);
  const absent=await call(undefined),empty=await call('');
  check('Missing credentials receive 401 with a Bearer challenge',absent.status===401&&/^Bearer resource_metadata="/.test(absent.headers['WWW-Authenticate']));
  check('Missing credentials disclose no error code in header or body',!absent.headers['WWW-Authenticate'].includes('error=')&&!Object.hasOwn(absent.body,'error'));
  check('Empty credentials disclose no error code',empty.status===401&&!empty.headers['WWW-Authenticate'].includes('error=')&&!Object.hasOwn(empty.body,'error'));
  check('Malformed tokens receive invalid_token and 401',invalid(await call('malformed')));
  check('A valid scoped token reaches the resource',(await call(issue())).status===200);
  check('The resource accepts the application/at+jwt media type',(await call(issue({},'application/at+jwt'))).status===200);
  check('The resource rejects ID-token and unknown media types',invalid(await call(issue({},'JWT')))&&invalid(await call(issue({},'other'))));
  check('Issuer comparison rejects a different origin',invalid(await call(issue({iss:'https://other.example'}))));
  check('Issuer comparison rejects normalized spelling differences',invalid(await call(issue({iss:driver.cfg.issuer+'/'})))&&invalid(await call(issue({iss:'https://CORPO.dev'}))));
  check('A token for another resource is rejected',invalid(await call(issue({aud:'https://other.example/mcp'}))));
  check('An audience array containing this resource is accepted',(await call(issue({aud:['https://other.example/mcp',driver.cfg.resource]}))).status===200);
  check('An audience array lacking this resource is rejected',invalid(await call(issue({aud:['https://other.example/mcp']}))));
  check('An empty or malformed audience array is rejected',invalid(await call(issue({aud:[]})))&&invalid(await call(issue({aud:[driver.cfg.resource,42]}))));
  const timeDelegate=a.perform.bind(a);let admissionTimesValid=true,eligibilityUsesAdmissionTime=true;
  try{
   for(const phase of ['verify','family'])for(const elapsed of [0,1,2]){
    a.time=NOW;let advanced=false;
    a.perform=async(type,event,data,session)=>{
     const reply=await timeDelegate(type,event,data,session);
     if(!advanced&&(phase==='verify'&&type==='urn:corpo:crypto'&&event==='verify'||phase==='family'&&type==='urn:corpo:store'&&event==='get'&&data.namespace==='families')){a.advance(elapsed);advanced=true;}
     return reply;
    };
    const response=await call(issue({exp:NOW+1}));
    assert.ok(advanced,'The '+phase+' reply must advance logical time');
    assert.equal(response.status,elapsed===0?200:401,phase+' reply at expiry offset '+elapsed+' must use admission time');
    if(elapsed)assert.ok(invalid(response),'Expired token must return invalid_token');
    admissionTimesValid=admissionTimesValid&&advanced;
    for(const temporal of [{nbf:NOW+1},{iat:NOW+61}]){
     a.time=NOW;advanced=false;
     const eligible=await call(issue(temporal));
     assert.ok(advanced,'Temporal eligibility must reach the '+phase+' reply');
     assert.equal(eligible.status,elapsed===0?401:200,phase+' reply must use current time for '+Object.keys(temporal)[0]);
     if(elapsed===0)assert.ok(invalid(eligible));
     eligibilityUsesAdmissionTime=eligibilityUsesAdmissionTime&&advanced;
    }
   }
  }finally{a.perform=timeDelegate;a.time=NOW;}
  check('Expiration uses current time after signature and family replies',admissionTimesValid);
  check('Not-before and issued-at eligibility use admission time',eligibilityUsesAdmissionTime);
  for(const patch of [{exp:undefined},{exp:'later'},{exp:null},{iat:undefined},{iat:'later'},{iat:null},{nbf:'later'},{nbf:null}]){
   const before=a.effects.length,response=await call(issue(patch));
   assert.ok(invalid(response));assert.equal(a.effects.slice(before).some(effect=>effect.type==='urn:corpo:store'&&effect.event==='get'&&effect.data.namespace==='families'),false,'Malformed temporal claim shapes must not reach family lookup');
  }
  check('Malformed temporal claim shapes are rejected before family lookup',true);
  check('Tokens expire at the exact current-time boundary',invalid(await call(issue({exp:NOW}))));
  check('A token expiring one second later remains valid',(await call(issue({exp:NOW+1}))).status===200);
  check('Missing or nonnumeric expiration is rejected',invalid(await call(issue({exp:undefined})))&&invalid(await call(issue({exp:'later'}))));
  check('Tokens issued beyond permitted clock skew are rejected',invalid(await call(issue({iat:NOW+61}))));
  check('A future not-before time is rejected',invalid(await call(issue({nbf:NOW+1}))));
  const insufficient=await call(issue({scope:'openid'})),similar=await call(issue({scope:'mcp:read-extra'}));
  check('Insufficient scope receives 403 and insufficient_scope',insufficient.status===403&&insufficient.body.error==='insufficient_scope'&&insufficient.headers['WWW-Authenticate']==='Bearer error="insufficient_scope", scope="mcp:read"');
  check('Scope matching does not accept a token prefix',similar.status===403&&similar.body.error==='insufficient_scope');
  check('A non-string scope is an invalid token',invalid(await call(issue({scope:['mcp:read']}))));
  check('Tokens from an unknown family are rejected',invalid(await call(issue({sid:'unknown-family'}))));
  await a.perform('urn:corpo:store','put',{namespace:'families',key:'family-1',value:{revoked:true}},0);
  check('Revoked token families are rejected',invalid(await call(issue())));
  await a.perform('urn:corpo:store','put',{namespace:'families',key:'family-1',value:{revoked:false}},0);
  const signed=issue(),chunks=signed.split('.');chunks[2]=(chunks[2][0]==='A'?'B':'A')+chunks[2].slice(1);
  check('A rejected processor signature result denies access',invalid(await call(chunks.join('.'))));
  const none=b64(JSON.stringify({alg:'none',typ:'at+jwt'}))+'.'+b64(JSON.stringify({iss:driver.cfg.issuer,aud:driver.cfg.resource,exp:NOW+300}))+'.';
  check('An unsecured token is rejected',invalid(await call(none)));
  const integrityToken=issue(),integrityParts=integrityToken.split('.');
  const integrityHeader=JSON.parse(Buffer.from(integrityParts[0],'base64url')),integrityClaims=JSON.parse(Buffer.from(integrityParts[1],'base64url'));
  const integrityEffects=[];
  const rejectTampered=async token=>{const before=a.effects.length,result=await call(token);integrityEffects.push(a.effects.slice(before));return invalid(result)};
  check('Integrity control accepts the original RSA signed token',(await call(integrityToken)).status===200);
  for(const [field,value] of [['sub','another-subject'],['scope','mcp:read admin'],['aud',[driver.cfg.resource,'https://other.example/mcp']],['exp',NOW+600]]){
   const payload=b64(JSON.stringify({...integrityClaims,[field]:value}));
   check('An unsigned '+field+' mutation is rejected',await rejectTampered(integrityParts[0]+'.'+payload+'.'+integrityParts[2]));
  }
  const changedHeader=b64(JSON.stringify({...integrityHeader,cty:'application/json'}));
  check('An otherwise valid unsigned header mutation is rejected',await rejectTampered(changedHeader+'.'+integrityParts[1]+'.'+integrityParts[2]));
  const changedKid=b64(JSON.stringify({...integrityHeader,kid:'attacker-key'}));
  check('An unsigned key identifier mutation is rejected',await rejectTampered(changedKid+'.'+integrityParts[1]+'.'+integrityParts[2]));
  const publicKey=a.signingKeys.keys.get(integrityHeader.kid).publicKey.export({format:'pem',type:'spki'});
  let confusionRejected=true;
  for(const [algorithm,digest] of [['HS256','sha256'],['HS384','sha384'],['HS512','sha512']]){
   const input=b64(JSON.stringify({...integrityHeader,alg:algorithm}))+'.'+integrityParts[1];
   const forged=input+'.'+createHmac(digest,publicKey).update(input).digest('base64url');
   confusionRejected=(await rejectTampered(forged))&&confusionRejected;
  }
  check('Public key HMAC algorithm confusion is rejected',confusionRejected);
  check('Integrity checks require the configured RSA verifier and never trust decoded claims',integrityEffects.every(effects=>{
   const crypto=effects.filter(e=>e.type==='urn:corpo:crypto');
   return crypto.length===1&&crypto[0].event==='verify'&&crypto[0].data.keyRef==='corpo'&&crypto[0].data.algorithm==='RS256'&&!effects.some(e=>e.type==='urn:corpo:store'&&e.event==='get'&&e.data.namespace==='families');
  }));
  check('Missing required identity and token identifiers are rejected',invalid(await call(issue({sub:undefined})))&&invalid(await call(issue({client_id:undefined})))&&invalid(await call(issue({jti:undefined}))));
  check('All denied token requests provide a Bearer challenge',a.responses.filter(r=>r.status===401||r.status===403).every(r=>/^Bearer [^\r\n]+/.test(r.headers['WWW-Authenticate'])));
  const action=(method,bearer,params={})=>driver.start('resource',{bearer,method,params,rpcId:method==='notifications/initialized'?undefined:17}).then(result=>result.response);
  const readToken=issue(),wrongScopeToken=issue({scope:'other:read'}),actionReplies=new Map();
  const unrelatedAudience='https://unrelated.example/mcp',wrongAudienceTokens=[['scalar',issue({aud:unrelatedAudience})],['singleton array',issue({aud:[unrelatedAudience]})]],intendedArrayToken=issue({aud:[unrelatedAudience,driver.cfg.resource]});
  let whoamiEffects=[];
  for(const method of ['initialize','notifications/initialized','tools/list','tools/call','ping']){
   const params=method==='tools/call'?{name:'whoami'}:{};
   const absent=await action(method,undefined,params);
   check('Demo '+method+' requires authentication',absent.status===401&&!JSON.stringify(absent.body).includes('subject-1'));
   const forbidden=await action(method,wrongScopeToken,params);
   check('Demo '+method+' requires its read scope',forbidden.status===403&&forbidden.body.error==='insufficient_scope'&&!JSON.stringify(forbidden.body).includes('subject-1'));
   for(const [form,bearer] of wrongAudienceTokens){
    const denied=await action(method,bearer,params);
    check('Demo '+method+' rejects an unrelated '+form+' audience',invalid(denied)&&!JSON.stringify(denied.body).includes('subject-1'));
   }
   const before=a.effects.length,allowed=await action(method,readToken,params);actionReplies.set(method,allowed);
   if(method==='tools/call')whoamiEffects=a.effects.slice(before);
   const expected=method==='notifications/initialized'?202:200;
   check('Demo '+method+' accepts the authorized read action',allowed.status===expected&&(expected===202?allowed.body==='':allowed.body.jsonrpc==='2.0'&&allowed.body.id===17&&allowed.body.result!==undefined));
   const arrayAllowed=await action(method,intendedArrayToken,params);
   check('Demo '+method+' accepts its intended audience within an array',arrayAllowed.status===expected&&JSON.stringify(arrayAllowed.body)===JSON.stringify(allowed.body));
  }
  const listed=actionReplies.get('tools/list').body.result.tools;
  check('Demo tool discovery exposes only the read-only whoami action',listed.length===1&&listed[0].name==='whoami'&&listed[0].inputSchema.type==='object'&&listed[0].inputSchema.additionalProperties===false&&Object.keys(listed[0].inputSchema.properties).length===0&&actionReplies.get('tools/call').body.result.content[0].text==='subject-1'&&!whoamiEffects.some(effect=>effect.type==='urn:corpo:store'&&effect.event!=='get'));
  check('Demo initialization and ping return the configured resource protocol',actionReplies.get('initialize').body.result.protocolVersion===driver.cfg.mcpVersion&&JSON.stringify(actionReplies.get('ping').body.result)==='{}');
  for(const [label,method,params] of [['method','resources/read',{}],['tool','tools/call',{name:'admin'}],['tool case','tools/call',{name:'WhoAmI'}],['missing tool','tools/call',{}]]){
   const response=await action(method,readToken,params);
   check('Unsupported demo '+label+' is denied without disclosing identity',response.status===200&&response.body.jsonrpc==='2.0'&&response.body.id===17&&response.body.error?.code===-32601&&response.body.result===undefined&&!JSON.stringify(response.body).includes('subject-1'));
  }
  const delegate=a.perform.bind(a);a.perform=async(type,event,data,session)=>{if(type==='urn:corpo:store'&&event==='get'&&data.namespace==='families')throw Error('Injected unavailable store');return delegate(type,event,data,session)};
  const unavailable=await call(issue());check('Processor failure returns unavailable instead of access',unavailable.status===503&&unavailable.body.error==='temporarily_unavailable');
  for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Missing declared resource assertion: '+name);
  for(const name of checks)assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared resource assertion: '+name);
  results.push({engine,profile,checks});console.log(profile+' / '+engine+': '+checks.length+' deterministic resource policy assertions passed');
 }finally{await host.close();a.close()}
}
const esc=v=>String(v).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
writeFileSync('evidence/resource-policy.xml','<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'" profile="shared">'+results.flatMap(r=>cases.map(c=>'<t:result scenario="'+c.id+'" engine="'+r.engine+'" profile="'+r.profile+'" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(name=>'<t:check>'+esc(name)+'</t:check>').join('')+c.claims.map(h=>'<t:claim href="'+esc(h)+'"/>').join('')+'</t:result>')).join('')+'</t:results>');
