import {execFileSync}from'node:child_process';import{readFileSync,writeFileSync}from'node:fs';import{createHash}from'node:crypto';import{sxmlPath}from'./toolchain.mjs';
execFileSync(sxmlPath(),['validate','--schema','schemas/profiles.xsd','authorization-profiles.xml']);
const profiles=JSON.parse(execFileSync(sxmlPath(),['xquery','--context-item=authorization-profiles.xml','--method=json','queries/profiles-json.xq'],{encoding:'utf8'}));
const strict=profiles.find(p=>p.id==='oauth21');if(strict.oidc||strict.implicit||strict.requestObjects||strict.codePkce!=='required'||JSON.stringify(strict.scopes)!=='["mcp:read"]')throw Error('The OAuth 2.1 profile cannot be weakened by the profile catalog');
writeFileSync('protocol/profiles.generated.mjs','export const sourceSHA256='+JSON.stringify(createHash('sha256').update(readFileSync('authorization-profiles.xml')).digest('hex'))+';\nexport const profiles='+JSON.stringify(profiles,null,2)+';\n');
