// Test-only I/O processors. Public fixture keys and predictable entropy are unsafe
// for services. No production adapter, network, filesystem, SQLite, or wall clock.
import {createHash,createPrivateKey,createPublicKey,sign,verify,constants} from 'node:crypto';
import {unsafeFixtureKeys} from './unsafe-fixture-keys.mjs';
import {EncryptionKeyring,joseEffect,rsaPrivateJWK,macVerify} from '../protocol/jose-encryption.mjs';
import {es256JWT,es256Valid,es256ValidJWK} from '../protocol/es256-node.mjs';
import {expectedReply} from '../protocol/jwt-expect.mjs';
import {jwkThumbprint,publicKeySet,selectKey} from '../protocol/jwk.mjs';
import {parseURIs} from '../protocol/uri.mjs';
import {imageValid,secretStrong} from '../protocol/bytes.mjs';

export const NOW=1795680000;
export const b64=value=>Buffer.from(value).toString('base64url');
export const hash=value=>createHash('sha256').update(value).digest('base64url');
const copy=value=>structuredClone(value);
const fixtureKeys=Object.fromEntries(Object.entries(unsafeFixtureKeys).map(([name,pem])=>{const privateKey=createPrivateKey(pem);return[name,{privateKey,publicKey:createPublicKey(privateKey)}]}));
function bytes(value,{empty=false}={}){
 if(typeof value!=='string'||(!empty&&!value)||!/^[A-Za-z0-9_-]*$/.test(value))throw Error('Invalid JOSE encoding');
 const result=Buffer.from(value,'base64url');if(result.toString('base64url')!==value)throw Error('Noncanonical JOSE encoding');return result;
}
function parts(jwt,{unsecured=false}={}){
 if(typeof jwt!=='string')throw Error('Invalid JWT');const chunks=jwt.split('.');if(chunks.length!==3)throw Error('Invalid JWT');
 const decode=s=>strictJSON(new TextDecoder('utf8',{fatal:true}).decode(bytes(s)));
 const header=decode(chunks[0]),claims=decode(chunks[1]);
 if(!header||typeof header!=='object'||Array.isArray(header)||!claims||typeof claims!=='object'||Array.isArray(claims))throw Error('Invalid JWT objects');
 if(typeof header.alg!=='string'||header.crit!==undefined||header.b64===false||header.kid!==undefined&&typeof header.kid!=='string'||header.typ!==undefined&&typeof header.typ!=='string'||header.cty!==undefined&&typeof header.cty!=='string')throw Error('Unsupported JOSE header');
 return{chunks,header,claims,signature:bytes(chunks[2],{empty:unsecured&&header.alg==='none'})};
}
function rsaKey(key){if(key?.asymmetricKeyType!=='rsa'||key.asymmetricKeyDetails?.modulusLength<2048)throw Error('Invalid RSA key');return key}

class FixtureSigningKeys {
 constructor(now){this.current='corpo-1';this.created=now;this.rotation=0;this.keys=new Map([[this.current,{...fixtureKeys.corpo}]]);}
 status(){return{created:this.created,current:this.current}}
 maintain({now,rotate,retainSeconds}){
  if(rotate){const old=this.keys.get(this.current);old.retiredAt=now;delete old.privateKey;this.current='fixture-rotation-'+(++this.rotation);this.created=now;this.keys.set(this.current,{...fixtureKeys.rotation})}
  for(const[kid,key]of this.keys)if(kid!==this.current&&key.retiredAt+retainSeconds<=now)this.keys.delete(kid);
  return this.status();
 }
 jwks(){return[...this.keys].map(([kid,key])=>({...key.publicKey.export({format:'jwk'}),kid,alg:'RS256',use:'sig'}))}
 // es256-signing: the issuer's P-256 signing key, published beside the RSA keys when the profile offers ES256.
 ec={kid:'corpo-es256-1',...fixtureKeys.es256};
 ecJWKS(){return[{...this.ec.publicKey.export({format:'jwk'}),kid:this.ec.kid,alg:'ES256',use:'sig'}]}
}

export const deterministicEffects=Object.freeze({
 'urn:corpo:authentication':['authentication.start','authentication.complete'],
 'urn:corpo:http':['http.response','http.expired','http.request-object','http.document','http.document.forget','http.fetch','http.uris'],
 'urn:corpo:crypto':['oidc-hash','jwt-decode','request-signature','mac-signature','key-status','key-maintain','random','hash','jwk-thumbprint','select-key','public-key-set','image-check','secret-strength','sign','verify','encrypt','decrypt','public-key','mac-sign'],
 'urn:corpo:store':['collect-budget','list','get','insert','put','cas','revoke-client-families'],
 'urn:corpo:clock':['now'],
 'urn:corpo:audit':['compatibility.applied'],
});
export class MissingFixtureError extends Error{}
export class DeterministicAdapters {
 constructor({seed='corpo-test',record=true,now=null,onResponse=()=>{},onExpired=()=>{},onAudit=()=>{},onFailure=()=>{},authTimeAvailable=false,googleAuthTime=NOW,...unsupported}={}){
  if(Object.keys(unsupported).length)throw Error('Unsupported deterministic adapter options: '+Object.keys(unsupported).join(', '));
  this.authenticationTransactions=new Map();this.authenticationCodes=new Map();this.seed=String(seed);this.counter=0;this.time=NOW;this.now=now||(()=>this.time);this.record=record;this.onResponse=onResponse;this.onExpired=onExpired;this.onAudit=onAudit;this.onFailure=onFailure;
  this.responses=[];this.effects=[];this.audit=[];this.expired=[];this.transcript=[];this.documents=new Map();this.googleCodes=new Map();this.records=new Map();this.keys={google:{...fixtureKeys.google},'self-issued':{...fixtureKeys['self-issued']}};this.encryptionKeys=new EncryptionKeyring();this.signingKeys=new FixtureSigningKeys(this.now());this.authTimeAvailable=authTimeAvailable;this.googleAuthTime=googleAuthTime;
 }
 random(){return hash(this.seed+'\0'+String(++this.counter))}
 // The provider's RSA-OAEP decryption key (OIDC Core 10.2), loaded on first use.
 async encryptionReady(){if(!this.encryptionKeys.refs.has('corpo'))this.encryptionKeys.set('corpo','corpo-enc-1',await rsaPrivateJWK(unsafeFixtureKeys.encryption));if(!this.encryptionKeys.currentSecret('corpo-codes'))this.encryptionKeys.setSecret('corpo-codes','codes-1',hash(this.seed+'\0sealed-authorization-codes'))}
 async encryptionJWKS(){await this.encryptionReady();return this.encryptionKeys.jwks('corpo')}
 advance(seconds){if(!Number.isFinite(seconds)||seconds<0)throw Error('Invalid logical time advance');this.time+=seconds;}
 jwt(ref,claims,type='JWT'){
  const key=ref==='corpo'?this.signingKeys.keys.get(this.signingKeys.current):this.keys[ref];
  const message=b64(JSON.stringify({alg:'RS256',typ:type,kid:ref==='corpo'?this.signingKeys.current:ref+'-1'}))+'.'+b64(JSON.stringify(claims));
  return message+'.'+sign('RSA-SHA256',Buffer.from(message),{key:rsaKey(key?.privateKey),padding:constants.RSA_PKCS1_PADDING}).toString('base64url');
 }
 // es256-signing: an ES256 JWT of the issuer, k from RFC 6979 (protocol/es256.mjs).
 es256JWT(claims,type='JWT'){return es256JWT(this.signingKeys.ec.privateKey,{typ:type,kid:this.signingKeys.ec.kid},claims)}
 async verifyJWT(ref,jwt,algorithm='RS256'){
  if(algorithm==='ES256'){try{const{chunks,header,claims,signature}=parts(jwt);if(ref!=='corpo'||header.alg!=='ES256'||header.kid!==this.signingKeys.ec.kid||!es256Valid(this.signingKeys.ec.publicKey,chunks[0]+'.'+chunks[1],signature))return{valid:false};return{valid:true,header,claims}}catch{return{valid:false}}}
  try{const{chunks,header,claims,signature}=parts(jwt);const key=ref==='corpo'?this.signingKeys.keys.get(header.kid)?.publicKey:this.keys[ref]?.publicKey;
   if(header.alg!=='RS256'||!verify('RSA-SHA256',Buffer.from(chunks[0]+'.'+chunks[1]),{key:rsaKey(key),padding:constants.RSA_PKCS1_PADDING},signature))return{valid:false};
   return{valid:true,header,claims};
  }catch{return{valid:false}}
 }
 issueGoogleCode(nonce,overrides={},challenge=null,{authorization=null,authTimeAvailable=this.authTimeAvailable}={}){
  let requested=false;if(authorization){try{const claim=JSON.parse(new URL(authorization).searchParams.get('claims')||'{}');requested=claim.id_token?.auth_time?.essential===true}catch{}}
  const claims={iss:'https://accounts.google.com',sub:'google-user-123',aud:'corpo-google-client.apps.googleusercontent.com',nonce,iat:this.now(),exp:this.now()+300,...(requested&&authTimeAvailable?{auth_time:this.googleAuthTime}:{}),...overrides};
  const code=this.random();this.googleCodes.set(code,{challenge,idToken:this.jwt('google',claims)});return code;
 }
 issueAuthenticationCode(state,overrides={}){
  const transaction=this.authenticationTransactions.get(state);if(!transaction)throw new MissingFixtureError('Unknown fixture authentication transaction');
  const code=this.random();this.authenticationCodes.set(code,{state,identity:{ok:true,issuer:transaction.issuer,subject:'fixture-authenticated-subject',auth_time:this.now(),reauthenticated:true,...copy(overrides)}});return code;
 }
 async perform(type,event,data,session,{signal}={}){
  signal?.throwIfAborted();
  if(!deterministicEffects[type]?.includes(event))throw Error('Unknown deterministic effect '+type+':'+event);
  const d=copy(data),request={type,event,session:String(session),data:copy(d)};if(this.record)this.effects.push(copy(request));
  this.transcript.push({direction:'request',...copy(request)});
  const result=expectedReply(event,d,await this.receive(type,event,d,session));this.transcript.push({direction:'reply',result:copy(result)});return copy(result);
 }
 async receive(type,event,d,session){
  if(type==='urn:corpo:authentication'){
   if(event==='authentication.start'){
    if(typeof d.state!=='string'||!d.state||typeof d.issuer!=='string')throw Error('Invalid fixture authentication transaction');
    this.authenticationTransactions.set(d.state,copy(d));return ['authentication.started',{state:d.state,redirect_uri:'https://fixture-authentication.invalid/login?state='+encodeURIComponent(d.state)}];
   }
   if(event==='authentication.complete'){
    const code=d.callback?.code,record=this.authenticationCodes.get(code);
    if(!record||record.state!==d.state||!this.authenticationTransactions.has(d.state))return ['authentication.completed',{ok:false,error:'access_denied'}];
    this.authenticationCodes.delete(code);this.authenticationTransactions.delete(d.state);return ['authentication.completed',copy(record.identity)];
   }
  }
  if(type==='urn:corpo:http'){
   if(event==='http.response'){if(this.record)this.responses.push(copy(d));await this.onResponse(copy(d));return null}
   if(event==='http.expired'){this.expired.push(copy(d));await this.onExpired(copy(d));return null}
   if(event==='http.uris')return['http.uris.ok',parseURIs(d.uris)];
   if(event==='http.document.forget')return['http.document.forget.ok',{}];
   if(event==='http.document'||event==='http.request-object'){
    if(!this.documents.has(d.url))throw new MissingFixtureError('No deterministic document fixture: '+d.url);
    return[event==='http.document'?'http.documented':'http.request-object.ok',copy(this.documents.get(d.url))];
   }
   if(event==='http.fetch'){
    if(d.url!=='https://oauth2.googleapis.com/token'||d.method!=='POST'||d.credentialRef!=='google-client-secret')throw new MissingFixtureError('No deterministic HTTP fixture: '+d.method+' '+d.url);
    const record=this.googleCodes.get(d.form.code);this.googleCodes.delete(d.form.code);
    const id_token=record&&(!record.challenge||hash(d.form.code_verifier)===record.challenge)?record.idToken:null;
    return['http.fetched',id_token?{status:200,body:{id_token,access_token:'google-fixture-'+this.random(),token_type:'Bearer',expires_in:300}}:{status:400,body:{error:'invalid_grant'}}];
   }
  }
  if(type==='urn:corpo:audit'){const record={event,...copy(d),session:String(session)};await this.onAudit(copy(record));this.audit.push(record);return['compatibility.applied.ok',{}]}
  if(type==='urn:corpo:clock')return['now.ok',{seconds:this.now()}];
  if(type==='urn:corpo:crypto'){
   if(event==='oidc-hash')return['oidc-hash.ok',{digest:createHash('sha256').update(d.value).digest().subarray(0,16).toString('base64url')}];
   if(event==='jwt-decode'){try{const{chunks,header,claims}=parts(d.jwt,{unsecured:true});return['jwt-decode.ok',{valid:true,header,claims,unsecured:chunks[2]===''}]}catch{return['jwt-decode.ok',{valid:false}]}}
   if(event==='request-signature'&&d.algorithm==='ES256'){try{const{chunks,header,signature}=parts(d.jwt);return['request-signature.ok',{valid:header.alg==='ES256'&&es256ValidJWK(d.jwk,chunks[0]+'.'+chunks[1],signature)}]}catch{return['request-signature.ok',{valid:false}]}}
   if(event==='request-signature'){try{const{chunks,header,signature}=parts(d.jwt),key=rsaKey(createPublicKey({key:d.jwk,format:'jwk'}));return['request-signature.ok',{valid:header.alg==='RS256'&&verify('RSA-SHA256',Buffer.from(chunks[0]+'.'+chunks[1]),{key,padding:constants.RSA_PKCS1_PADDING},signature)}]}catch{return['request-signature.ok',{valid:false}]}}
   if(event==='mac-signature')return['mac-signature.ok',{valid:typeof d.secret==='string'&&d.secret.length>0&&await macVerify(d.secret,d.jwt)}];
   if(event==='key-status')return['key-status.ok',this.signingKeys.status()];
   if(event==='key-maintain')return['key-maintain.ok',this.signingKeys.maintain(d)];
   if(event==='random')return['random.ok',{values:Array.from({length:d.count},()=>this.random())}];
   if(event==='hash')return['hash.ok',{digest:hash(d.value)}];
   if(event==='select-key')return['select-key.ok',selectKey(d)];
   if(event==='public-key-set')return['public-key-set.ok',{valid:publicKeySet(d.jwks,{ec:d.ec===true,ecSignatures:d.ecSignatures===true})}];
   if(event==='jwk-thumbprint')return['jwk-thumbprint.ok',await jwkThumbprint(d.jwk,hash)];
   if(event==='image-check')return['image-check.ok',{valid:imageValid(d)}];
   if(event==='secret-strength')return['secret-strength.ok',{strong:secretStrong(d)}];
   if(event==='sign'&&d.algorithm==='ES256'&&d.keyRef==='corpo')return['sign.ok',{jwt:await this.es256JWT(d.claims,d.type)}];
   if(event==='sign')return['sign.ok',{jwt:this.jwt(d.keyRef,d.claims,d.type)}];
   if(event==='verify')return['verify.ok',await this.verifyJWT(d.keyRef,d.jwt,d.algorithm)];
   if(['encrypt','decrypt','public-key','mac-sign'].includes(event)){await this.encryptionReady();return joseEffect(event,d,this.encryptionKeys,{'self-issued':{...this.keys['self-issued'].publicKey.export({format:'jwk'})}},{randomBytes:size=>createHash('sha512').update(this.random()).digest().subarray(0,size)})}
  }
  if(type==='urn:corpo:store'){
   const key=JSON.stringify([d.namespace,d.key]),record=this.records.get(key);
   const secretCollision=()=>d.namespace==='clients'&&typeof d.value?.client_secret_hash==='string'&&[...this.records].some(([other,r])=>other!==key&&JSON.parse(other)[0]==='clients'&&r.value?.client_secret_hash===d.value.client_secret_hash);
   if(event==='collect-budget'){let removed=0;for(const[k,v]of this.records)if(['auth-budget','client-assertions','dpop-proofs','grant-assertions','attestation-challenges','dpop-nonces'].includes(JSON.parse(k)[0])&&v.value.expires<=d.now){this.records.delete(k);removed++}return['collect-budget.ok',{removed}]}
   if(event==='list'){
    if(d.namespace!=='families'||typeof d.subject!=='string'||!d.subject||!Number.isInteger(d.limit)||d.limit<1||d.limit>1000||(d.cursor!==undefined&&typeof d.cursor!=='string'))throw Error('Invalid subject-scoped grant list');
    const rows=[...this.records].filter(([key,record])=>JSON.parse(key)[0]==='families'&&record.value.subject===d.subject&&Buffer.compare(Buffer.from(JSON.parse(key)[1]),Buffer.from(d.cursor??''))>0).map(([key,record])=>({key:JSON.parse(key)[1],version:record.version,value:copy(record.value)})).sort((a,b)=>Buffer.compare(Buffer.from(a.key),Buffer.from(b.key)));
    return ['list.ok',{items:rows.slice(0,d.limit),truncated:rows.length>d.limit,nextCursor:rows.length>d.limit?rows[d.limit-1].key:''}];
   }
   if(event==='get')return['get.ok',record?{found:true,version:record.version,value:copy(record.value)}:{found:false}];
   if(event==='insert'){const inserted=!record&&!secretCollision();if(inserted)this.records.set(key,{version:1,value:copy(d.value)});return['insert.ok',{inserted}]}
   if(event==='put'){if(secretCollision())throw Error('UNIQUE constraint failed: clients_unique_secret_hash');this.records.set(key,{version:record?record.version+1:1,value:copy(d.value)});return['put.ok',{}]}
   if(event==='revoke-client-families'){let revoked=0;for(const [k,r] of this.records)if(JSON.parse(k)[0]==='families'&&r.value.client_id===d.clientId&&!r.value.revoked){r.value.revoked=true;r.version++;revoked++;}return['revoke-client-families.ok',{revoked}]};
   if(event==='cas'){const updated=record?.version===d.version;if(updated){if(secretCollision())throw Error('UNIQUE constraint failed: clients_unique_secret_hash');this.records.set(key,{version:record.version+1,value:copy(d.value)})}return['cas.ok',{updated}]}
  }
  throw Error('Unhandled deterministic effect '+type+':'+event);
 }
 close(){}
}

// Fixture JWT parser: rejects duplicate members just like the processor contract.
function strictJSON(text) {
  let n=0;
  const ws=()=>{while(/[ \r\n\t]/.test(text[n] || '\0'))n++};
  function string(){const start=n++;while(n<text.length){if(text[n]==='\\'){n+=2;continue}if(text[n++]==='"')return JSON.parse(text.slice(start,n))}throw Error('Invalid JSON string')}
  function value(depth=0){
    if(depth>64)throw Error('JSON nesting too deep');ws();const c=text[n];
    if(c==='"')return string();
    if(c==='{') {n++;ws();const out=Object.create(null);if(text[n]==='}'){n++;return out}for(;;){ws();if(text[n]!=='"')throw Error('Invalid JSON key');const key=string();if(Object.hasOwn(out,key))throw Error('Duplicate JSON member');ws();if(text[n++]!==':')throw Error('Invalid JSON object');out[key]=value(depth+1);ws();const end=text[n++];if(end==='}')return out;if(end!==',')throw Error('Invalid JSON object')}}
    if(c==='['){n++;ws();const out=[];if(text[n]===']'){n++;return out}for(;;){out.push(value(depth+1));ws();const end=text[n++];if(end===']')return out;if(end!==',')throw Error('Invalid JSON array')}}
    const m=/^(?:true|false|null|-?(?:0|[1-9]\d*)(?:\.\d+)?(?:[eE][+-]?\d+)?)/.exec(text.slice(n));if(!m)throw Error('Invalid JSON value');n+=m[0].length;const result=JSON.parse(m[0]);if(typeof result==='number' && !Number.isFinite(result))throw Error('Invalid JSON number');return result;
  }
  const result=value();ws();if(n!==text.length)throw Error('Trailing JSON input');return result;
}
