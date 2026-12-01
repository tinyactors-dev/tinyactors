// The parsers of the HTTP boundary (protocol/transport-core.mjs), checked against
// the parameter registry they were generated from.
import{sourceSHA256}from'./protocol/parameters.generated.mjs';
import{readFileSync}from'node:fs';import{createHash}from'node:crypto';
if(createHash('sha256').update(readFileSync(new URL('./protocol/parameters.xml',import.meta.url))).digest('hex')!==sourceSHA256)throw Error('Parameter registry changed; rebuild before starting');
export*from'./protocol/transport-core.mjs';
