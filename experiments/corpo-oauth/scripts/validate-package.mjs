// Static packaging check, after compilation. Does not execute any chart.
import assert from 'node:assert/strict';
import {readFileSync,existsSync} from 'node:fs';
import {resolve,relative,dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';
const root=fileURLToPath(new URL('..',import.meta.url));
const packed=JSON.parse(execFileSync('npm',['pack','--dry-run','--json','--ignore-scripts'],{cwd:root,encoding:'utf8'}))[0];
const paths=new Set(packed.files.map(file=>file.path));
for(const path of paths)assert.ok(!/(^|\/)(?:\.keys|\.dashboard[^/]*|\.env[^/]*|testing|node_modules)(?:\/|$)|\.sqlite|\.(?:pem|key|p12|pfx)$/.test(path),'Private/test state in runtime package: '+path);
const seen=new Set();
function inspect(name){
 if(seen.has(name))return;seen.add(name);assert.ok(paths.has(name),'Missing runtime module: '+name);
 const path=resolve(root,name);assert.ok(existsSync(path),'Missing generated runtime source: '+name);
 if(!/\.(mjs|js)$/.test(name))return;
 const source=readFileSync(path,'utf8');
 for(const match of source.matchAll(/(?:\bfrom\s*|\bimport\s*\(\s*|\bimport\s*)['"]([^'"]+)['"]/g)){
  if(!match[1].startsWith('.'))continue;
  const target=relative(root,resolve(dirname(path),match[1]));assert.ok(!target.endsWith('.ts'),'Runtime imports TypeScript from package: '+name);
  inspect(target);
 }
}
inspect('provider.mjs');
for(const path of ['contracts/messages.xsd','contracts/json.xsd','authorization-profiles.xml','compatibility.xml'])assert.ok(paths.has(path),'Missing runtime data: '+path);
console.log('Runtime package import closure and private-state exclusions passed: '+seen.size+' modules/data files');
