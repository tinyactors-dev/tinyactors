import {spawn,execFileSync} from 'node:child_process';import {writeFileSync,readFileSync,mkdirSync,copyFileSync} from 'node:fs';
const configuredStages=JSON.parse(readFileSync(new URL('./test-stages.json',import.meta.url),'utf8'));
const requested=[];
for(let i=2;i<process.argv.length;i++){
 if(process.argv[i]!=='--stage'||!process.argv[i+1]||process.argv[i+1].startsWith('--')){
  console.error('Usage: node test-runner.mjs [--stage <exact stage name>]...');process.exit(2);
 }
 const name=process.argv[++i];
 if(!configuredStages.some(stage=>stage[0]===name)){console.error('Unknown test stage: '+name);process.exit(2)}
 requested.push(name);
}
const focused=requested.length>0;
const stages=focused?configuredStages.filter(stage=>requested.includes(stage[0])):configuredStages;
const reportPath=focused?'evidence/focused-run.xml':'evidence/test-run.xml';
const runStarted=performance.now();
const runId=crypto.randomUUID(),started=new Date().toISOString();let fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();const results=[];let status='running',failed=false;
let publication=null,publicationDirty=false,publicationError=null;
function queuePublication(){if(process.env.CORPO_DASHBOARD_PUBLISH==='0')return;publicationDirty=true;if(publication)return;publication=(async()=>{do{publicationDirty=false;try{await publicationError=null}catch(e){publicationError=e;console.error('Dashboard publication: '+e.message)}}while(publicationDirty)})().finally(()=>{publication=null});}
const esc=x=>String(x).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
async function report(current=''){
 writeFileSync(reportPath,'<?xml version="1.0"?><t:run xmlns:t="urn:corpo:tests" id="'+runId+'" started="'+started+'" updated="'+new Date().toISOString()+'" fingerprint="'+fingerprint+'" status="'+status+'" scope="'+(focused?'focused':'full')+'" elapsed-ms="'+Math.round(performance.now()-runStarted)+'" current="'+esc(current)+'">'+results.map(r=>'<t:stage name="'+esc(r.name)+'" file="'+r.file+'" status="'+r.status+'" elapsed-ms="'+r.elapsedMs+'"/>').join('')+'</t:run>');
 mkdirSync('evidence/runs',{recursive:true});copyFileSync(reportPath,'evidence/runs/'+runId+'.xml');
 execFileSync('python3',['build-progress.py'],{stdio:'inherit'});queuePublication();
}
try{for(const file of ['compile-profiles.mjs','compile-parameters.mjs','compile-compatibility.mjs','compile-contracts.mjs','compile-xstate.mjs'])execFileSync(process.execPath,[file],{stdio:'inherit'});fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();await report('Starting');for(const [name,file,env]of stages){await report(name);console.log('\nTesting '+name);const stageStarted=performance.now();const code=await new Promise((resolve,reject)=>{const p=spawn(file.endsWith('.py')?'python3':process.execPath,[file],{stdio:'inherit',env:{...process.env,...env}});p.on('error',reject);p.on('exit',c=>resolve(c))});const elapsedMs=Math.round(performance.now()-stageStarted);results.push({name,file,status:code===0?'passed':'failed',elapsedMs});console.log(name+': '+elapsedMs+' ms');if(code!==0){failed=true;break}}if(execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim()!==fingerprint){failed=true;console.error('Sources changed during this run; rerun for current evidence')}status=failed?'failed':'passed'}catch(e){failed=true;status='failed';console.error(e.message)}
try{await report(failed?'Needs attention':focused?'All selected suites passed':'All configured suites passed')}catch(e){failed=true;console.error('Progress publication failed: '+e.message)}
while(publication)await publication;if(publicationError){failed=true;console.error('Final dashboard synchronization failed')}console.log((focused?'Focused':'Full')+' test run: '+Math.round(performance.now()-runStarted)+' ms');process.exitCode=failed?1:0;
