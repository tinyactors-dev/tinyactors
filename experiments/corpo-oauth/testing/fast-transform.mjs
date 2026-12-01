// Scope adaptation only: retain the same assertion bodies and deterministic
// processor fixtures while removing subprocess/compiler and other-engine work.
export function transformFastSuite(source){
 if(/from ['"](?:\.\/testing\/|\.\/)test-tools\.mjs['"]/.test(source))return source;
 let text=source.replace(/import\s*\{\s*XStateHost\s*\}\s*from\s*'\.\/xstate-runtime\.mjs';?/g,'');
 for(const module of ['node:fs','node:child_process']){
  const pattern=new RegExp("import\\s*\\{([^}]+)\\}\\s*from\\s*'"+module+"';?",'g');
  text=text.replace(pattern,(_,list)=>{const names=list.split(',').map(n=>n.trim()).filter(n=>n&&!['execFileSync','writeFileSync'].includes(n));return names.length?"import {"+names.join(',')+"} from '"+module+"';":'';});
 }
 const runtimes=/(\[\[(?:'[^']+'\s*,\s*(?:CLIHost|EmbeddedHost|XStateHost))\](?:\s*,\s*\['[^']+'\s*,\s*(?:CLIHost|EmbeddedHost|XStateHost)\])*\])/g;
 text=text.replace(runtimes,' actorRuntimes($1)');
 text=text.replace(/\bof\s*(\['oauth21'\s*,\s*'oidc-dynamic'\])/g,'of testProfiles($1)').replace(/\bof\s*(\['oidc-dynamic'\s*,\s*'oauth21'\])/g,'of testProfiles($1)');
 text=text.replace(/\bof\s*(\['(?:oauth21|oidc-dynamic)'\])/g,'of testProfiles($1)');
 text=text.replace('of modes)','of testVariants(modes))');
 return "import {actorRuntimes,testProfiles,testVariants,XStateHost,execFileSync,writeFileSync} from './testing/test-tools.mjs';\n"+text;
}
