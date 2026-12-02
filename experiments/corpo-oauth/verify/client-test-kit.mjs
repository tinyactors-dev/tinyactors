// What the client verifier's tests share (verify-client-test.mjs,
// verify-client-mcp-test.mjs, verify-client-rp-test.mjs,
// verify-client-native-test.mjs): each run of the verifier in a process of its
// own (verify/run-client.mjs --json), two at a time; the
// check that a mutant fails what it breaks and nothing else; the scenario
// file's declared checks, and the evidence.
import assert from 'node:assert/strict';
import {execFile,execFileSync} from 'node:child_process';
import {writeFileSync,mkdirSync} from 'node:fs';
import {availableParallelism} from 'node:os';
import {sxmlPath} from '../toolchain.mjs';
import {sourceFingerprint} from '../testing/source-fingerprint.mjs';

// The verifier's runs (child processes) stamp their evidence with this
// project's source fingerprint, which its ledger compares, only when given it.
process.env.OAUTH_VERIFY_FINGERPRINT ??= sourceFingerprint();

export function suite(xmlFile) {
  execFileSync(sxmlPath(),['validate','--schema','schemas/features.xsd',xmlFile]);
  const cases=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item='+xmlFile,'--method=json','queries/features-json.xq'],{encoding:'utf8'}));
  const checks=[];
  const check=(name,value,detail='')=>{assert.ok(value,name+' '+detail);checks.push(name)};
  /** Every declared check discharged, nothing undeclared, then the evidence. */
  const finish=(evidenceFile,summary)=>{
    for(const c of cases)for(const name of c.checks)assert.ok(checks.includes(name),'Undischarged XML check '+name);
    for(const name of new Set(checks))assert.ok(cases.some(c=>c.checks.includes(name)),'Undeclared assertion '+name);
    const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
    const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');
    writeFileSync(evidenceFile,'<?xml version="1.0"?><t:results xmlns:t="urn:corpo:tests" profile="complete" fingerprint="'+fingerprint+'">'+cases.map(c=>'<t:result scenario="'+c.id+'" engine="tinyactors-embedded" profile="complete" status="passed" assertions="'+c.checks.length+'">'+c.checks.map(n=>'<t:check>'+esc(n)+'</t:check>').join('')+'</t:result>').join('')+'</t:results>\n');
    console.log(summary+': '+checks.length+' checks passed');
  };
  return {cases,check,finish};
}

/** One run of the client verifier; args: --mutant NAME --out DIR. */
export const run=(target,args=[])=>new Promise((resolve,reject)=>execFile(process.execPath,['verify/run-client.mjs',target,'--json',...args],{maxBuffer:64<<20,timeout:400000},(error,stdout,stderr)=>{
  try{resolve(JSON.parse(stdout))}catch{reject(Error('verify/run-client.mjs '+target+' '+args.join(' ')+' failed: '+(stderr||error?.message||'').slice(-2000)))}
}));
// Two runs at a time: each run is a lab world and a verifier host, a few hundred MB.
export async function pool(jobs,size=Math.max(1,Math.min(2,availableParallelism()))){const results=new Array(jobs.length);let next=0;await Promise.all(Array.from({length:size},async()=>{while(next<jobs.length){const i=next++;results[i]=await jobs[i]()}}));return results}
export const failed=result=>Object.entries(result.verdicts).filter(([,v])=>v.status==='failed').map(([c])=>c);
export const status=(result,claim)=>result.verdicts[claim]?.status;
export const set=(...groups)=>groups.flat();

/** The base runs and each mutant of mutants {name: [must fail, may fail]}, in parallel. */
export async function runAll(base,target,mutants) {
  mkdirSync('build/verify/mutants',{recursive:true});
  const names=Object.keys(mutants);
  const results=await pool([...base.map(([t,args=[]])=>()=>run(t,args)),...names.map(m=>()=>run(target,['--mutant',m,'--out','build/verify/mutants']))]);
  return {base:results.slice(0,base.length),mutants:Object.fromEntries(names.map((m,i)=>[m,results[base.length+i]]))};
}

/** A mutant fails every claim it must, and none but those it may. */
export function mutantCaught(result,baseline,[must,may]) {
  const broken=failed(result),missing=must.filter(c=>!broken.includes(c)),extra=broken.filter(c=>!must.includes(c)&&!may.includes(c));
  return {ok:missing.length===0&&extra.length===0&&failed(baseline).length===0,detail:'missing '+JSON.stringify(missing)+' extra '+JSON.stringify(extra.map(c=>[c,result.verdicts[c].observation]))};
}
