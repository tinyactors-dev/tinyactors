// Test-only selection and declaration loading. Full verification retains the
// original runtimes, XSD validation and XQuery implementation. The fast context
// runs the same actor assertions, with only TinyActors and no compiler processes.
import {execFileSync as execute} from 'node:child_process';
import {readFileSync,writeFileSync as write} from 'node:fs';
export const fastContext=globalThis[Symbol.for('corpo.fast-tests')];
export const XStateHost=fastContext?class ForbiddenXStateHost{constructor(){throw Error('XState is excluded from the TinyActors fast suite')}}:(await import('../xstate-runtime.mjs')).XStateHost;
// The runtimes a test runs on: the embedded binding by default; CORPO_RUNTIMES
// (a comma-separated list of embedded, cli, xstate) opts the others in.
const runtimeNames={EmbeddedHost:'embedded',CLIHost:'cli',XStateHost:'xstate'};
export function actorRuntimes(runtimes){
 const wanted=fastContext?['embedded']:(process.env.CORPO_RUNTIMES??'embedded').split(',').map(s=>s.trim());
 const selected=runtimes.filter(([,Type])=>wanted.includes(runtimeNames[Type.name]??Type.name));
 if(!selected.length&&runtimes.length)throw Error('No selected runtime ('+wanted.join(', ')+') among '+runtimes.map(([name])=>name).join(', '));
 return selected;
}
const decode=s=>s.replace(/&(#x[0-9a-f]+|#[0-9]+|amp|lt|gt|quot|apos);/gi,(_,n)=>n[0]==='#'?String.fromCodePoint(parseInt(n.slice(n[1].toLowerCase()==='x'?2:1),n[1].toLowerCase()==='x'?16:10)):({amp:'&',lt:'<',gt:'>',quot:'"',apos:"'"}[n]));
function declarations(file){
 const xml=readFileSync(file,'utf8');if(/<!DOCTYPE|<!ENTITY/i.test(xml))throw Error('Test declaration DTDs are unsupported');
 const root={tag:'document',attrs:{},children:[]},stack=[root];
 for(const match of xml.matchAll(/<!--[\s\S]*?-->|<\?[\s\S]*?\?>|<!\[CDATA\[[\s\S]*?\]\]>|<([^>]+)>/g)){
  if(!match[1])continue;const token=match[1].trim();
  if(token[0]==='/'){const name=token.slice(1).trim();if(stack.pop()?.name!==name)throw Error('Unbalanced test declarations: '+file);continue;}
  const name=/^[^\s/]+/.exec(token)?.[0];if(!name)throw Error('Invalid test declaration: '+file);
  const attrs=Object.fromEntries([...token.slice(name.length).matchAll(/([^\s=]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g)].map(m=>[m[1],decode(m[2]??m[3])]));
  const node={name,tag:name.split(':').at(-1),attrs,children:[]};stack.at(-1).children.push(node);if(!token.endsWith('/'))stack.push(node);
 }
 if(stack.length!==1)throw Error('Unclosed test declarations: '+file);return root.children[0];
}
const descendants=(node,tag)=>node.children.flatMap(c=>[...(c.tag===tag?[c]:[]),...descendants(c,tag)]);
const strings=(node,keys)=>Object.fromEntries(keys.map(k=>[k,node.attrs[k]??'']));
function cases(file,query){
 const root=declarations(file),scenario=root.children.filter(n=>n.tag==='scenario');
 return scenario.map(c=>{
  const base={id:c.attrs['xml:id']??'',claims:descendants(c,'a').filter(a=>a.attrs.rel==='specification').map(a=>a.attrs.href??'')};
  if(query.endsWith('features-json.xq'))return{...base,checks:c.children.filter(n=>n.tag==='check').map(n=>n.attrs.name??'')};
  const interaction=query.endsWith('oidc-interactions-json.xq');
  return{...base,...(interaction?{}:{fixture:c.attrs.fixture??'',profile:c.attrs.profile??root.attrs.profile??''}),steps:c.children.filter(n=>n.tag==='step').map(step=>({[interaction?'name':'id']:step.attrs.name??'',operation:step.attrs.operation??'',params:step.children.filter(n=>n.tag==='param').map(n=>strings(n,interaction?['name','value','ref','omit','type']:['name','value','ref','omit','type','transform'])),assertions:step.children.filter(n=>n.tag==='assert').map(n=>strings(n,interaction?['path','equals','ref','type']:['path','equals','type']))}))};
 });
}
export function execFileSync(command,args,options){
 if(!fastContext)return execute(command,args,options);
 if(command==='python3'&&args[0]==='fingerprint.py')return fastContext.fingerprint+'\n';
 if(args[0]==='validate'){fastContext.skippedSchemaValidation.add(args.at(-1));return '';}
 if(args[0]==='xquery'){
  const file=args.find(a=>a.startsWith('--context-item='))?.slice('--context-item='.length),query=args.at(-1);
  if(file&&['features-json.xq','scenarios-json.xq','oidc-interactions-json.xq'].some(q=>query.endsWith(q)))return JSON.stringify(cases(file,query));
 }
 throw Error('Unexpected subprocess in TinyActors fast suite: '+command+' '+args.join(' '));
}

export function testProfiles(profiles){return fastContext?.selection?.profile?profiles.filter(p=>p===fastContext.selection.profile):profiles;}
export function testVariants(variants){return fastContext?.selection?.variant?variants.filter(v=>v.join('/')===fastContext.selection.variant):variants;}
export function writeFileSync(file,data,options){if(fastContext?.captureWrites){fastContext.writes.push({file:String(file),data:String(data)});return;}return write(file,data,options);}
