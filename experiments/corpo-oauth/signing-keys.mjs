import {generateKeyPairSync,createPublicKey,createPrivateKey,createHash,randomBytes} from 'node:crypto';
import {existsSync,readFileSync,writeFileSync,renameSync,mkdirSync,chmodSync,openSync,fsyncSync,closeSync,readdirSync,unlinkSync} from 'node:fs';
import {join} from 'node:path';
const keyId=/^[A-Za-z0-9_-]+$/;
function flush(path){const fd=openSync(path,'r');try{fsyncSync(fd)}finally{closeSync(fd)}}
// Primitive key storage; the maintenance chart chooses rotation and retention times.
export class SigningKeys {
 constructor({directory=null,legacy,now}){
  this.directory=directory;this.current='corpo-1';this.created=now;this.persisted=false;
  this.keys=new Map([[this.current,{publicKey:createPublicKey(legacy),privateKey:legacy}]]);
  if(!directory)return;
  mkdirSync(directory,{recursive:true,mode:0o700});chmodSync(directory,0o700);
  const path=join(directory,'signing-keyring.json');if(!existsSync(path))return;
  const m=JSON.parse(readFileSync(path));if(!keyId.test(m.current)||!Number.isSafeInteger(m.created)||!Array.isArray(m.keys))throw Error('Invalid signing key manifest');
  this.keys=new Map(m.keys.map(k=>{if(!keyId.test(k.kid))throw Error('Invalid key identifier');return[k.kid,{publicKey:createPublicKey({key:k.jwk,format:'jwk'}),retiredAt:k.retiredAt}]}));
  if(this.keys.size!==m.keys.length)throw Error('Duplicate signing key identifier');
  this.current=m.current;this.created=m.created;const item=this.keys.get(this.current);if(!item)throw Error('Missing active signing key');
  const privatePath=join(directory,'signing-'+this.current+'.pem');chmodSync(privatePath,0o600);item.privateKey=createPrivateKey(readFileSync(privatePath));
  if(JSON.stringify(createPublicKey(item.privateKey).export({format:'jwk'}))!==JSON.stringify(item.publicKey.export({format:'jwk'})))throw Error('Signing key does not match manifest');
  this.persisted=true;
 }
 status(){return{created:this.created,current:this.current}}
 persistState(keys,current,created){
  if(!this.directory)return;
  const directory=this.directory,activePath=join(directory,'signing-'+current+'.pem');
  if(!existsSync(activePath)){writeFileSync(activePath,keys.get(current).privateKey.export({type:'pkcs8',format:'pem'}),{mode:0o600,flag:'wx'});flush(activePath)}
  const manifest={current,created,keys:[...keys].map(([kid,k])=>({kid,jwk:k.publicKey.export({format:'jwk'}),...(k.retiredAt!==undefined?{retiredAt:k.retiredAt}:{})}))};
  const tmp=join(directory,'signing-keyring-'+randomBytes(8).toString('hex')+'.tmp');
  try{writeFileSync(tmp,JSON.stringify(manifest),{mode:0o600,flag:'wx'});flush(tmp);renameSync(tmp,join(directory,'signing-keyring.json'));flush(directory)}finally{if(existsSync(tmp))unlinkSync(tmp)}
 }
 removeRetiredPrivateKeys(){
  if(!this.directory)return;
  const active='signing-'+this.current+'.pem';for(const file of readdirSync(this.directory))if(/^signing-[A-Za-z0-9_-]+\.pem$/.test(file)&&file!==active)unlinkSync(join(this.directory,file));
 }
 maintain({now,rotate,retainSeconds}){
  const keys=new Map([...this.keys].map(([kid,k])=>[kid,{...k}]));let current=this.current,created=this.created,changed=!this.persisted;
  if(rotate){
   const privateKey=generateKeyPairSync('rsa',{modulusLength:2048}).privateKey,publicKey=createPublicKey(privateKey),kid=createHash('sha256').update(JSON.stringify(publicKey.export({format:'jwk'}))).digest('base64url');
   const old=keys.get(current);old.retiredAt=now;delete old.privateKey;keys.set(kid,{publicKey,privateKey});current=kid;created=now;changed=true;
  }
  for(const[kid,k]of keys)if(kid!==current&&k.retiredAt+retainSeconds<=now){keys.delete(kid);changed=true}
  // Publish the new signer only after its key and manifest have been committed.
  if(changed){this.persistState(keys,current,created);this.keys=keys;this.current=current;this.created=created;this.persisted=true}
  this.removeRetiredPrivateKeys();return this.status();
 }
 jwks(){return[...this.keys].map(([kid,k])=>({...k.publicKey.export({format:'jwk'}),kid,alg:'RS256',use:'sig'}))}
}
