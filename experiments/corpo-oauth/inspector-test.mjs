import {browserFetch as fetch} from './testing/callback-navigation.mjs';
import assert from 'node:assert/strict';
import {startServer} from './server.mjs';
for(const actorRuntime of ['tinyactors','xstate']){
 const key='admin-inspector-test-key-32-chars-minimum',app=await startServer({port:0,actorRuntime,inspectorKey:key});
 try{
 assert.equal((await fetch(app.origin+'/inspect/runtime.xml')).status,401);
 const client=await fetch(app.origin+'/register',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({redirect_uris:['https://rp.example/cb']})}).then(r=>r.json());
 const secret='highly-sensitive-browser-state';
 const u=new URL(app.origin+'/authorize');u.search=new URLSearchParams({client_id:client.client_id,response_type:'code',redirect_uri:'https://rp.example/cb',scope:'mcp:read',code_challenge:'a'.repeat(43),code_challenge_method:'S256',state:secret});
 await fetch(u,{redirect:'manual'});
 const xml=await fetch(app.origin+'/inspect/runtime.xml',{headers:{Authorization:'Bearer '+key}}).then(r=>r.text());
 assert.match(xml,/i:instance/);assert.match(xml,/chart="authorize"/);assert.ok(!xml.includes(secret));assert.ok(!xml.includes(client.client_id));assert.ok(!xml.includes(client.client_secret||'NEVER'));assert.ok(!xml.includes('code_challenge'));
 console.log(actorRuntime+': inspector shows active actors without request credentials');
 }finally{await app.close()}
}
