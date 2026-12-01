import {execFileSync} from 'node:child_process';
import {readFileSync,writeFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {sxmlPath} from './toolchain.mjs';
execFileSync(sxmlPath(),['validate','--schema','schemas/parameters.xsd','protocol/parameters.xml']);
const endpoints=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=protocol/parameters.xml','--method=json','queries/parameters-json.xq'],{encoding:'utf8'}));
const digest=createHash('sha256').update(readFileSync('protocol/parameters.xml')).digest('hex');
writeFileSync('protocol/parameters.generated.mjs','export const sourceSHA256='+JSON.stringify(digest)+';\nexport const endpoints='+JSON.stringify(endpoints,null,2)+';\n');
