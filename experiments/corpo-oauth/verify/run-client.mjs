// The client verifier's runner: node verify/run-client.mjs verify/targets/<x>.xml
//
// Runs the verifier charts for a client role (oauth-client, mcp-client) of the
// target on @tinyactors/node, with the real probes (verify/client-probes.mjs:
// HTTPS listeners with a test CA; verify/probes.mjs: crypto) and the target's
// client-driver binding, every message checked against
// verify/contracts/processors.xsd. It writes evidence/verify-<target>.xml (the
// ledger's evidence format, one verdict per claim) and build/verify/<target>.html.
// Claims of the role that no chart judged are listed as unchecked: the report
// never claims more than it ran. verify/run.mjs calls runClientVerifier for
// client roles.
import {readFileSync,writeFileSync,mkdirSync,existsSync} from 'node:fs';
import {fileURLToPath,pathToFileURL} from 'node:url';
import {dirname,join,resolve,basename} from 'node:path';
import {readDescriptor,evidenceStamp} from './documents.mjs';
import {PoliteNetwork} from './pilot/network.mjs';
import {loadContracts,validate,messageSchema} from './contract.mjs';
import {cryptoProbe,httpProbe,Network} from './probes.mjs';
import {testPKI,Listeners} from './client-probes.mjs';

const here=dirname(fileURLToPath(import.meta.url));
const root=join(here,'..');
export const CLIENT_ROLES={'oauth-client':'client-oauth.scxml','mcp-client':'client-mcp.scxml','relying-party':'client-rp.scxml','native-application':'client-native.scxml'};
const PROCESSORS=['urn:verify:listener','urn:verify:crypto','urn:verify:client-driver','urn:verify:http'];

/** A target descriptor (verify/schemas/target.xsd), validated, as JSON. */
export function readTarget(path) {
  const target=readDescriptor(path);
  target.path=resolve(path);return target;
}

/** The role's claims and where the verifier checks each (work/verify-client-verify-coverage.xml). */
export function coverage(role) {
  const file=join(root,'work/verify-client-verify-coverage.xml');if(!existsSync(file))return [];
  const text=readFileSync(file,'utf8'),out=[];
  for(const m of text.matchAll(/<v:claim\b([^>]*?)(?:\/>|>([\s\S]*?)<\/v:claim>)/g)){
    const attr=name=>new RegExp('\\b'+name+'="([^"]*)"').exec(m[1])?.[1]??'';
    if(attr('roles').split(' ').includes(role))out.push({claim:attr('id'),chart:attr('chart'),state:attr('state'),status:attr('status'),reason:(m[2]||'').replace(/<[^>]+>/g,'').trim()});
  }
  return out;
}

const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;');

/** Runs the client verifier for one role of a target. options: {role, mutant,
    evidence (false: write nothing to evidence/), out (a directory for the
    evidence instead), report (a directory for evidence/ and build/verify/, as
    verify/run.mjs writes them), timeoutMs, log}. Returns {target, role, verdicts, rounds, unchecked, errors}. */
export async function runClientVerifier(targetOrPath,{role=null,mutant=null,evidence=true,out=null,report=null,timeoutMs=600000,log=()=>{},bindingOptions={}}={}) {
  const target=typeof targetOrPath==='string'?readTarget(targetOrPath):targetOrPath;
  role??=target.roles.find(r=>CLIENT_ROLES[r]);
  if(!CLIENT_ROLES[role])throw Error(target.name+' has no client role the verifier knows ('+target.roles.join(', ')+')');
  const chartFile=CLIENT_ROLES[role];
  const tinyactors=await import('@tinyactors/node');
  const contracts=loadContracts();
  const server=readFileSync(join(here,'charts/client-server.js'),'utf8');
  const compiled=tinyactors.compileCharts([{name:chartFile,text:readFileSync(join(here,'charts',chartFile),'utf8')}],{resolver:(base,source)=>{if(source==='client-server.js')return server;throw Error('Unknown source '+source)}});
  const image=compiled.image;compiled.close();
  const pki=testPKI();
  const listeners=new Listeners({pki});
  const crypto=cryptoProbe();
  const module=target.bindings['client-driver'];
  if(!module)throw Error(target.name+' names no client-driver binding');
  const {createBinding}=await import(pathToFileURL(resolve(dirname(target.path||target.file||join(here,'targets/x.xml')),module)).href);
  const binding=await createBinding({role,target,listeners,pki,mutant,options:bindingOptions});
  const errors=[];
  const trace=process.env.VERIFY_TRACE?line=>process.stderr.write(line+'\n'):null;
  const check=(type,event,direction,data)=>{
    const message=messageSchema(contracts,type,event,direction);
    if(!message){errors.push(type+' '+event+': no such message in the contracts');return false}
    const problems=validate(message.schema,{type,event,data});
    if(problems.length){errors.push(message.id+': '+problems.join('; '));return false}
    return true;
  };
  let finish,host;const done=new Promise(r=>finish=r);
  // The http probe reads what the client publishes (its metadata document), at the
  // addresses the binding gives for the client's own sites (binding.connect).
  // A target not declared a test (<v:conduct kind="test"/>) is someone else's
  // client: what the verifier fetches from its sites goes through the polite
  // network (verify/pilot/network.mjs), only to the target's own hosts.
  const conduct=target.conduct||{kind:'production'};
  const network=conduct.kind==='test'?new Network({ca:[pki.ca.toString()],connect:binding.connect||{}})
    :new PoliteNetwork({ca:[pki.ca.toString()],connect:binding.connect||{},intervalMs:conduct.intervalMs??1000,budgets:clientBudgets(target,conduct),log:report?join(report,'build/verify/'+target.name+'.network.jsonl'):null});
  const http=httpProbe(network);
  const processors={'urn:verify:listener':listeners,'urn:verify:crypto':crypto,'urn:verify:client-driver':binding,'urn:verify:http':http};
  host=new tinyactors.Host(image,{system:'verify-client',datamodel:'native',
    onDone:(actor,donedata)=>finish({donedata}),
    onError:(actor,error)=>finish({error}),
    onHandlerError:error=>errors.push('handler: '+String(error.message||error)),
    ioProcessors:Object.fromEntries(PROCESSORS.map(type=>[type,{receive(send){
      const event=send.event,data=JSON.parse(JSON.stringify(send.data??{})),session=send.session;
      if(trace)trace('> '+event+' '+JSON.stringify(data).slice(0,200));
      if(!check(type,event,['request'],data)){send.fail();return}
      const context={deliver:(name,payload)=>{if(trace)trace('< '+name+' '+JSON.stringify(payload).slice(0,200));if(!check(type,name,['event'],payload))return;if(!host.closed)try{host.send(session,name,payload)}catch{}}};
      return Promise.resolve().then(()=>processors[type].perform(event,data,context)).then(result=>{
        if(!result||host.closed)return;
        if(!check(type,result[0],['reply','event'],result[1])){send.fail();return}
        send.answer(result[0],result[1]);
      },error=>{errors.push(type+' '+event+': '+String(error.message||error));if(!host.closed)send.fail()});
    }}]))});
  const features=target.features||[];
  host.spawn(chartFile.replace(/\.scxml$/,''),{params:{target:{name:target.name,role,features}}});
  let timer;const outcome=await Promise.race([done,new Promise(r=>{timer=setTimeout(()=>r({error:Error('The verifier did not finish in '+timeoutMs+' ms')}),timeoutMs)})]);
  clearTimeout(timer);
  host.close();await listeners.close();await binding.close?.();
  if(outcome.error)throw outcome.error;
  const {verdicts,rounds}=outcome.donedata;
  const covered=coverage(role);
  const unchecked=covered.filter(c=>!verdicts[c.claim]).map(c=>({claim:c.claim,reason:c.reason||(c.chart?'The chart '+c.chart+' did not reach a verdict':'No verifier chart checks it')}));
  const result={target:target.name,role,mutant,chart:'verify/charts/'+chartFile,verdicts,rounds,unchecked,errors,listenerLog:listeners.log};
  if(report)writeEvidence(result,{out:join(report,'evidence'),html:join(report,'build/verify')});
  else if(evidence||out)writeEvidence(result,{out});
  log(summaryLine(result));
  return result;
}

/** The hosts a client target's descriptor names, each with the conduct's budget. */
function clientBudgets(target,conduct) {
  const budgets={};
  for(const address of [target.issuer,...(target.resources||[]),...Object.values(target.addresses||{})]){try{budgets[new URL(address).hostname]=conduct.budget||200}catch{}}
  for(const [host,budget] of Object.entries(conduct.hosts||{}))budgets[host]=budget||conduct.budget||200;
  return budgets;
}

/** The result in verify/run.mjs's report shape: verdicts as statuses, entries, unchecked, violations. */
export function runReport(target,result) {
  return {target,kind:'client',verdicts:Object.fromEntries(Object.entries(result.verdicts).map(([c,v])=>[c,v.status])),
    entries:Object.entries(result.verdicts).map(([claim,v])=>({claim,chart:result.chart,state:v.state,status:v.status,observation:v.observation})),
    unchecked:result.unchecked,violations:result.errors.map(problem=>({chart:result.chart,direction:'contract',problems:[problem]})),client:result};
}

export function summaryLine(result) {
  const counts={};for(const v of Object.values(result.verdicts))counts[v.status]=(counts[v.status]||0)+1;
  return result.target+(result.mutant?' ['+result.mutant+']':'')+' ('+result.role+'): '+Object.entries(counts).map(([k,n])=>n+' '+k).join(', ')+'; '+result.unchecked.length+' unchecked'+(result.errors.length?'; '+result.errors.length+' contract errors':'');
}

/** evidence/verify-<target>.xml and build/verify/<target>.html. */
export function writeEvidence(result,{out=null,html:htmlDirectory=null}={}) {
  const name=result.target+(result.mutant?'-'+result.mutant:'');
  const dir=out||join(root,'evidence');mkdirSync(dir,{recursive:true});
  const verdicts=Object.entries(result.verdicts).sort(([a],[b])=>a<b?-1:1);
  const failed=verdicts.some(([,v])=>v.status==='failed');
  const xml='<?xml version="1.0" encoding="utf-8"?>\n<t:results xmlns:t="urn:corpo:tests" xmlns:v="urn:corpo:verify" kind="verification" target="'+esc(result.target)+'" role="'+esc(result.role)+'"'+(result.mutant?' mutant="'+esc(result.mutant)+'"':'')+' profile="deployment" '+evidenceStamp()+'>\n'
    +' <t:result scenario="verify-'+esc(result.role)+'" engine="tinyactors-embedded" profile="deployment" status="'+(failed?'failed':'passed')+'" assertions="'+verdicts.length+'">\n'
    +verdicts.map(([claim,v])=>'  <v:verdict claim="'+esc(claim)+'" status="'+esc(v.status)+'" chart="'+esc(result.chart)+'" state="'+esc(v.state)+'">'+esc(v.observation)+'</v:verdict>\n').join('')
    +' </t:result>\n'
    +result.rounds.map(r=>' <v:round name="'+esc(r.round)+'" state="'+esc(r.state)+'">'+r.reports.map(p=>'<v:report action="'+esc(p.action)+'" ok="'+(p.ok?'true':'false')+'">'+esc(JSON.stringify(p.report||{}).slice(0,400))+'</v:report>').join('')+'<v:requests>'+esc(r.requests)+'</v:requests>'+(r.handshakes.length?'<v:handshakes>'+esc(r.handshakes.join('; '))+'</v:handshakes>':'')+'</v:round>\n').join('')
    +result.unchecked.map(u=>' <v:unchecked claim="'+esc(u.claim)+'">'+esc(u.reason)+'</v:unchecked>\n').join('')
    +result.errors.map(e=>' <v:error>'+esc(e)+'</v:error>\n').join('')
    +'</t:results>\n';
  writeFileSync(join(dir,'verify-'+name+'.xml'),xml);
  const html=htmlDirectory||join(root,'build/verify');mkdirSync(html,{recursive:true});
  const colour={passed:'#1a7f37',failed:'#cf222e','not-claimed':'#6e7781','not-observable':'#9a6700'};
  writeFileSync(join(html,name+'.html'),'<!doctype html><meta charset="utf-8"><title>Verifier: '+esc(name)+'</title><style>:root{color-scheme:light dark}body{font:14px/1.45 system-ui,sans-serif;margin:16px;max-width:1100px}td,th{border-bottom:1px solid #8884;padding:4px 8px;text-align:left;vertical-align:top}table{border-collapse:collapse;width:100%}code{font-size:12px}</style>'
    +'<h1>'+esc(result.target)+(result.mutant?' (mutant '+esc(result.mutant)+')':'')+'</h1><p>Role '+esc(result.role)+', chart <code>'+esc(result.chart)+'</code>. '+esc(summaryLine(result))+'</p>'
    +'<h2>Verdicts</h2><table><tr><th>Claim</th><th>Verdict</th><th>State</th><th>Observation</th></tr>'+verdicts.map(([c,v])=>'<tr><td><code>'+esc(c)+'</code></td><td style="color:'+(colour[v.status]||'inherit')+'">'+esc(v.status)+'</td><td>'+esc(v.state)+'</td><td>'+esc(v.observation)+'</td></tr>').join('')+'</table>'
    +'<h2>Rounds</h2><table><tr><th>Round</th><th>Client reports</th><th>Requests the verifier saw</th></tr>'+result.rounds.map(r=>'<tr><td>'+esc(r.round)+'</td><td>'+r.reports.map(p=>esc((p.ok?'ok ':'not ok ')+JSON.stringify(p.report||{}).slice(0,200))).join('<br>')+'</td><td>'+esc(r.requests)+(r.handshakes.length?'<br>refused handshakes: '+esc(r.handshakes.join('; ')):'')+'</td></tr>').join('')+'</table>'
    +'<h2>Not checked ('+result.unchecked.length+')</h2><table>'+result.unchecked.map(u=>'<tr><td><code>'+esc(u.claim)+'</code></td><td>'+esc(u.reason)+'</td></tr>').join('')+'</table>'
    +(result.errors.length?'<h2>Contract errors</h2><ul>'+result.errors.map(e=>'<li>'+esc(e)+'</li>').join('')+'</ul>':''));
}

if(process.argv[1]&&resolve(process.argv[1])===fileURLToPath(import.meta.url)){
  const args=process.argv.slice(2),flag=name=>args.includes(name),value=name=>args.includes(name)?args[args.indexOf(name)+1]:null;
  const path=args.find(a=>a.endsWith('.xml'));
  if(!path){console.error('usage: node verify/run-client.mjs verify/targets/<target>.xml [--mutant NAME] [--no-evidence | --out DIR] [--json]');process.exit(2)}
  const mutant=value('--mutant');
  const result=await runClientVerifier(path,{mutant,evidence:!flag('--no-evidence')&&!value('--out'),out:value('--out'),log:flag('--json')?()=>{}:console.log});
  if(flag('--json'))process.stdout.write(JSON.stringify(result));
  else if(!flag('--no-evidence'))console.log('evidence/verify-'+result.target+(mutant?'-'+mutant:'')+'.xml, build/verify/'+result.target+(mutant?'-'+mutant:'')+'.html');
  process.exit(Object.values(result.verdicts).some(v=>v.status==='failed')?1:0);
}
