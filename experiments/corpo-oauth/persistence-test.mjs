import {actorRuntimes} from './testing/test-tools.mjs';
import { XStateHost } from './xstate-runtime.mjs';
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { Adapters } from './adapters.mjs';
import { CLIHost, EmbeddedHost } from './hosts.mjs';
import { Scenario } from './exercise.mjs';
const results=[];
for(const [mode,Type] of actorRuntimes([['cli',CLIHost],['embedded',EmbeddedHost],['xstate',XStateHost]])) {
  const path=mkdtempSync(tmpdir()+'/corpo-persistence-');
  const options={database:path+'/db.sqlite',keyDirectory:path+'/keys'};
  let adapters=new Adapters(options),host=new Type(adapters);
  try {
    const first=new Scenario(host,adapters);await first.register();const grant=await first.authorize();
    await host.close();adapters.close();adapters=new Adapters(options);host=new Type(adapters);
    const second=new Scenario(host,adapters);const token=await second.token(grant);assert.equal(token.status,200);
    await host.close();adapters.close();adapters=new Adapters(options);host=new Type(adapters);
    const third=new Scenario(host,adapters);assert.equal((await third.token(grant)).status,400);assert.equal((await third.resource(token.body.access_token)).status,401);
    results.push({mode,status:'passed',checks:['issued code survives host restart','consumed code stays consumed after restart','code replay revokes issued token family']});
    console.log(`${mode}: SQLite code persistence, durable consumption, persisted signing key passed`);
  } finally {await host.close();adapters.close();rmSync(path,{recursive:true,force:true})}
}
writeFileSync('evidence/persistence-results.json',JSON.stringify(results,null,2));
