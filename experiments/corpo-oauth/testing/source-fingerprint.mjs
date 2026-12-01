// The source fingerprint evidence is stamped with: a hash of the inputs listed
// in fingerprint-inputs.json (fingerprint.py computes the same).
import {globSync,existsSync,readFileSync,statSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {fileURLToPath} from 'node:url';
export const projectRoot=fileURLToPath(new URL('../',import.meta.url));
export function sourceFingerprint(){
 const inputs=JSON.parse(readFileSync(projectRoot+'fingerprint-inputs.json','utf8'));
 const isFile=p=>existsSync(projectRoot+p)&&statSync(projectRoot+p).isFile();
 const files=new Set(inputs.files.filter(isFile));
 for(const pattern of inputs.patterns)for(const p of globSync(pattern,{cwd:projectRoot}))if(isFile(p))files.add(p);
 const hash=createHash('sha256');
 for(const p of [...files].sort((a,b)=>a<b?-1:a>b?1:0))hash.update(p+'\0').update(readFileSync(projectRoot+p)).update('\0');
 return hash.digest('hex');
}
