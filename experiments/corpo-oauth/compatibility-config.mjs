import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { profiles,sourceSHA256 } from './protocol/compatibility.generated.mjs';
export function compatibilityProfiles(){
 const actual=createHash('sha256').update(readFileSync(new URL('./compatibility.xml',import.meta.url))).digest('hex');
 if(actual!==sourceSHA256)throw Error('Compatibility XML changed: run npm run compile:compatibility before starting');
 return structuredClone(profiles);
}
