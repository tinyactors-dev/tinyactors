import {actorRuntimes} from './testing/test-tools.mjs';
import assert from 'node:assert/strict';import {mkdtempSync,rmSync,readdirSync} from 'node:fs';import {tmpdir} from 'node:os';import {join} from 'node:path';import {Adapters,config} from './adapters.mjs';import {CLIHost,EmbeddedHost} from './hosts.mjs';import {XStateHost} from './xstate-runtime.mjs';
for(const [name,Type]of actorRuntimes([['cli',CLIHost],['tinyactors',EmbeddedHost],['xstate',XStateHost]])){
 const directory=mkdtempSync(join(tmpdir(),'corpo-keys-'));let adapters=new Adapters({keyDirectory:directory}),host=new Type(adapters);try{
 const token=adapters.jwt('corpo',{test:'old'});await host.spawn('maintenance',{cfg:config()});await host.idle();const first=adapters.signingKeys.current;const persist=adapters.signingKeys.persistState;adapters.signingKeys.persistState=()=>{throw Error('injected key persistence failure')};assert.throws(()=>adapters.signingKeys.maintain({now:adapters.time,rotate:true,retainSeconds:600}));assert.equal(adapters.signingKeys.current,first);assert.equal((await adapters.verifyJWT('corpo',token)).valid,true);adapters.signingKeys.persistState=persist;
 await host.advance(86400);assert.notEqual(adapters.signingKeys.current,first);assert.equal((await adapters.verifyJWT('corpo',token)).valid,true);assert.equal(adapters.signingKeys.jwks().length,2);assert.equal(readdirSync(directory).filter(n=>/^signing-.*\.pem$/.test(n)).length,1);
 const fresh=adapters.jwt('corpo',{test:'new'});const current=adapters.signingKeys.current;await host.close();adapters.close();adapters=new Adapters({keyDirectory:directory});host=new Type(adapters);assert.equal(adapters.signingKeys.current,current);assert.equal((await adapters.verifyJWT('corpo',fresh)).valid,true);
 // The statechart chooses when a retired verification key is removed.
 adapters.time=1795680000+86400;await host.spawn('maintenance',{cfg:config(undefined,adapters.time)});await host.idle();await host.advance(601);assert.equal((await adapters.verifyJWT('corpo',token)).valid,false);assert.equal((await adapters.verifyJWT('corpo',fresh)).valid,true);
 console.log(name+': rotation, overlap, restart and retired-key removal passed');
 }finally{await host.close();adapters.close();rmSync(directory,{recursive:true,force:true})}
}
