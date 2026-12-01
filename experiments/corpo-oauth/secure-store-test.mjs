// Bundled storage mechanics, separate from deterministic chart verification.
import assert from 'node:assert/strict';
import {mkdtempSync,mkdirSync,writeFileSync,statSync,chmodSync,existsSync,symlinkSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {execFileSync} from 'node:child_process';
import {Adapters} from './adapters.mjs';
import {DatabaseSync} from 'node:sqlite';
import {unsafeFixtureKeys} from './testing/unsafe-fixture-keys.mjs';
const directory=mkdtempSync(join(tmpdir(),'corpo-private-storage-')),parent=join(directory,'storage'),keys=join(directory,'keys');
const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
try{
 mkdirSync(parent,{mode:0o755});mkdirSync(keys,{mode:0o700});writeFileSync(join(keys,'corpo.pem'),unsafeFixtureKeys.corpo,{mode:0o600});
 const database=join(parent,'oauth.sqlite'),accountDatabase=join(parent,'accounts.sqlite'),options={database,accountDatabase,keyDirectory:keys,liveGoogle:true,record:false};
 const check=()=>{for(const path of [database,accountDatabase])for(const suffix of ['','-wal','-shm','-journal'])if(existsSync(path+suffix))assert.equal(statSync(path+suffix).mode&0o777,0o600,path+suffix);assert.equal(statSync(parent).mode&0o777,0o755,'Existing parent directory permissions must not be changed');};
 let adapters=new Adapters(options);
 try{await adapters.perform('urn:corpo:store','put',{namespace:'clients',key:'private',value:{sensitive:'fixture'}},1);await adapters.perform('urn:corpo:store','put',{namespace:'identities',key:'private',value:{sensitive:'fixture'}},1);check();}finally{adapters.close();}
 // Exercise real SQLite, including separate connections racing to assign one secret.
 adapters=new Adapters(options);const peer=new Adapters(options);
 try{
  const insert=(adapter,key,value)=>adapter.perform('urn:corpo:store','insert',{namespace:'clients',key,value},1);
  const attempts=await Promise.all([insert(adapters,'secret-owner-a',{client_secret_hash:'forced-collision'}),insert(peer,'secret-owner-b',{client_secret_hash:'forced-collision'})]);
  assert.deepEqual(attempts.map(reply=>reply[1].inserted),[true,false]);
  const rejected=await peer.perform('urn:corpo:store','get',{namespace:'clients',key:'secret-owner-b'},1);assert.equal(rejected[1].found,false,'Secret collision must not create another client');
  for(const [key,value]of [['public-null-a',{client_secret_hash:null}],['public-null-b',{client_secret_hash:null}],['public-absent-a',{}],['public-absent-b',{}]])assert.equal((await insert(adapters,key,value))[1].inserted,true,'Public clients do not share a confidential credential');
  await assert.rejects(()=>peer.perform('urn:corpo:store','put',{namespace:'clients',key:'overwrite-collision',value:{client_secret_hash:'forced-collision'}},1),/UNIQUE constraint failed/);
 }finally{peer.close();adapters.close();}
 const legacyPath=join(parent,'legacy-duplicates.sqlite'),legacy=new DatabaseSync(legacyPath);
 try{
  legacy.exec('CREATE TABLE records (namespace TEXT, key TEXT, version INTEGER NOT NULL, value TEXT NOT NULL, PRIMARY KEY(namespace,key))');
  const insert=legacy.prepare('INSERT INTO records VALUES (?,?,1,?)');for(const key of ['legacy-a','legacy-b'])insert.run('clients',key,JSON.stringify({client_secret_hash:'existing-duplicate'}));
 }finally{legacy.close();}
 assert.throws(()=>new Adapters({...options,database:legacyPath}),/UNIQUE constraint failed/,'Unsafe existing credential ownership must fail startup');
 const unchanged=new DatabaseSync(legacyPath,{readOnly:true});try{assert.equal(unchanged.prepare("SELECT count(*) AS n FROM records WHERE namespace='clients' AND json_extract(value,'$.client_secret_hash')='existing-duplicate'").get().n,2,'Startup failure must not delete or reassign existing clients');}finally{unchanged.close();}
 chmodSync(database,0o666);chmodSync(accountDatabase,0o666);adapters=new Adapters(options);try{check();}finally{adapters.close();}
 const alias=join(parent,'alias.sqlite');symlinkSync(database,alias);assert.throws(()=>new Adapters({...options,database:alias}),/non-symlink|ELOOP/);check();
 writeFileSync('evidence/secure-store.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'"><t:result scenario="secure-sqlite-custody" engine="sqlite-adapter" status="passed" assertions="12"/></t:results>');
 console.log('SQLite storage: private database/sidecars, safe existing-file tightening, unchanged parents, symlink refusal and atomic secret uniqueness checked');
}finally{rmSync(directory,{recursive:true,force:true});}
