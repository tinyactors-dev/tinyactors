// Canonical TinyActors state engine, deterministic processors, one compiled image.
// Independent worker hosts preserve every actor assertion without other runtimes.
import {readFileSync,writeFileSync,renameSync,mkdirSync,existsSync,readdirSync} from 'node:fs';
import {spawn} from 'node:child_process';
import {Worker} from 'node:worker_threads';
import {availableParallelism} from 'node:os';
import {sourceFingerprint,projectRoot} from './testing/source-fingerprint.mjs';
import {compileCharts} from '@tinyactors/node';
const startedAt=performance.now(),started=new Date().toISOString(),id=crypto.randomUUID(),fingerprint=sourceFingerprint();
const coreFiles=['deterministic-processors-test.mjs','deterministic-actor-test.mjs','token-error-taxonomy-test.mjs','runtime-quiescence-test.mjs','token-deadline-test.mjs','resource-policy-test.mjs','token-compliance-test.mjs','registration-compliance-test.mjs','pkce-policy-test.mjs','redirect-transport-test.mjs','redirect-match-test.mjs','access-token-type-test.mjs','google-freshness-test.mjs','google-interop-compliance-test.mjs','request-object-compliance-test.mjs','oidc-features-test.mjs','oidc-interactions-test.mjs','oidc-registration-policy-test.mjs','authorization-response-test.mjs','revocation-policy-test.mjs','cimd-policy-test.mjs','security-token-policy-test.mjs','client-metadata-policy-test.mjs','profile-test.mjs','compatibility-test.mjs','xml-scenarios.mjs','testing/fast-maintenance-test.mjs'];
const extraFiles=readdirSync('.').filter(file=>file.endsWith('-test.mjs')&&!file.startsWith('xstate-')).filter(file=>{
 const source=readFileSync(file,'utf8');
 return /from ['"]\.\/testing\/deterministic-adapters\.mjs['"]/.test(source)&&!/from ['"]\.\/(?:server|adapters)\.mjs['"]/.test(source);
});
const files=[...new Set([...coreFiles,...extraFiles])];
const configured=JSON.parse(readFileSync('test-stages.json','utf8')),jobs=[];
for(const file of files){
 if(file==='google-interop-compliance-test.mjs')for(const profile of ['oauth21','oidc-dynamic'])for(const variant of ['code/query','code/form_post',...(profile==='oidc-dynamic'?['id_token/fragment','id_token/form_post','id_token token/fragment','id_token token/form_post']:[])])jobs.push({file,selection:{profile,variant}});
 else if(/of\s+(?:testProfiles\()?\s*\[['"]oauth21['"]\s*,\s*['"]oidc-dynamic['"]/.test(readFileSync(file,'utf8')))for(const profile of ['oauth21','oidc-dynamic'])jobs.push({file,selection:{profile}});
 else jobs.push({file});
}
jobs.forEach((job,index)=>job.id=index);
const results=[],workers=[],writes=new Map(),skipped=new Set();let status='passed',budgetTimer;
try{
 const charts=readdirSync('charts').filter(n=>n.endsWith('.scxml')).map(name=>({name,text:readFileSync('charts/'+name,'utf8')}));
 const compiled=compileCharts(charts,{resolver:(base,source)=>readFileSync(new URL(source,new URL('charts/',import.meta.url)),'utf8')});
 const bytes=compiled.image,image=new SharedArrayBuffer(bytes.length);new Uint8Array(image).set(bytes);compiled.close();
 let next=0,completed=0;
 await new Promise((resolve,reject)=>{
  budgetTimer=setTimeout(()=>reject(Error('Fast suite exceeded the 2800ms execution allowance')),Math.max(1,2800-(performance.now()-startedAt)));
  const dispatch=worker=>{if(next<jobs.length)worker.postMessage(jobs[next++]);};
  for(let i=0;i<Math.min(9,availableParallelism(),jobs.length);i++){
   const worker=new Worker(new URL('testing/fast-worker.mjs',import.meta.url),{workerData:{fingerprint,image,files}});workers.push(worker);
   worker.on('error',reject);worker.on('message',result=>{
    if(result.ready){dispatch(worker);return;}
    results.push(result);for(const write of result.writes??[]){const entries=writes.get(write.file)??[];entries.push(write.data);writes.set(write.file,entries);}for(const path of result.skipped??[])skipped.add(path);
    if(result.status!=='passed'){status='failed';console.error(jobs[result.id].file+': '+result.error);}
    if(++completed===jobs.length)resolve();else dispatch(worker);
   });
  }
 });
 if(sourceFingerprint()!==fingerprint)throw Error('Sources changed during the fast run; rerun for current evidence');
}catch(error){status='failed';console.error(error.stack??error);}
clearTimeout(budgetTimer);
await Promise.all(workers.map(worker=>worker.terminate()));
// Merge only real results; shards never overwrite one another's evidence.
for(const [file,fragments] of writes){let data=fragments[0];
 if(fragments.length>1){
  if(file.endsWith('.json'))data=JSON.stringify(fragments.flatMap(fragment=>JSON.parse(fragment)),null,2);
  else{const parts=fragments.map(fragment=>{const match=/^(\s*(?:<\?xml[^>]*>\s*)?<([\w:]+)\b[^>]*>)([\s\S]*)<\/\2>\s*$/.exec(fragment);if(!match)throw Error('Cannot merge evidence '+file);return match;});data=parts[0][1]+parts.map(part=>part[3]).join('')+'</'+parts[0][2]+'>';}
 }
 const temporary=file+'.'+process.pid;writeFileSync(temporary,data);renameSync(temporary,file);
}
const stages=files.map(file=>{const suite=results.filter(result=>jobs[result.id].file===file);return{name:configured.find(stage=>stage[1]===file)?.[0]??file,file,status:suite.length&&suite.length===jobs.filter(job=>job.file===file).length&&suite.every(result=>result.status==='passed')?'passed':'failed',elapsedMs:Math.round(suite.reduce((sum,result)=>sum+result.elapsedMs,0))};});
const elapsedMs=Math.round(performance.now()-startedAt);
if(elapsedMs>2800){status='failed';console.error('Fast suite exceeded its 2800ms execution allowance (3000ms total command budget).');}
const report={id,started,updated:new Date().toISOString(),fingerprint,status,engine:'tinyactors-embedded',datamodel:'ecmascript',elapsedMs,budgetMs:3000,stages,schemaValidation:'separate-verification',skippedSchemaValidation:[...skipped]};
mkdirSync('evidence',{recursive:true});const temporary='evidence/fast-run.json.'+process.pid;writeFileSync(temporary,JSON.stringify(report,null,2)+'\n');renameSync(temporary,'evidence/fast-run.json');
console.log('TinyActors fast suite: '+status+', '+stages.filter(s=>s.status==='passed').length+'/'+files.length+' suites, '+elapsedMs+' ms (maximum total command: 3000 ms).');
if(process.env.CORPO_FAST_FEEDBACK!=='0'&&existsSync(projectRoot+'testing/fast-feedback.mjs')){const worker=spawn(process.execPath,['--use-env-proxy',projectRoot+'testing/fast-feedback.mjs',projectRoot+'evidence/fast-run.json'],{cwd:projectRoot,detached:true,stdio:'ignore',env:process.env});worker.unref();}
process.exitCode=status==='passed'?0:1;
