import { authorizationProfile } from './profile-config.mjs';
import { SigningKeys } from './signing-keys.mjs';
import { strictJSON } from './transport.mjs';
import { fetchDocument } from './document-fetch.mjs';
import { es256JWT, es256Valid, es256ValidJWK } from './protocol/es256-node.mjs';
import { EncryptionKeyring, joseEffect, generateEncryptionKey, macVerify } from './protocol/jose-encryption.mjs';
import {clientMetadataFetchOptions,forgetClientMetadata} from './client-metadata-validation.mjs';
import { DatabaseSync } from 'node:sqlite';
import { createHash, randomBytes, generateKeyPairSync, createPrivateKey, createPublicKey, sign, verify, constants, X509Certificate } from 'node:crypto';
import { readFileSync, writeFileSync, existsSync, mkdirSync, openSync, closeSync, fstatSync, fchmodSync, lstatSync, constants as fsConstants } from 'node:fs';
import {expectedReply} from './protocol/jwt-expect.mjs';
import {jwkThumbprint,publicKeySet,selectKey} from './protocol/jwk.mjs';
import {parseURIs} from './protocol/uri.mjs';
import {imageValid,secretStrong} from './protocol/bytes.mjs';

export const b64 = value => Buffer.from(value).toString('base64url');
export const hash = value => createHash('sha256').update(value).digest('base64url');
export const random = () => randomBytes(32).toString('base64url');
// Token endpoint JSON has a deliberately small, strict decoding boundary. The
// chart validates token semantics; the HTTP processor validates representation.
async function tokenJSON(response) {
  if((response.headers.get('content-type')||'').split(';')[0].trim().toLowerCase()!=='application/json'){await response.body?.cancel().catch(()=>{});throw Error('Google token response must be JSON');}
  const limit=256*1024,length=response.headers.get('content-length');
  if(length!==null && /^\d+$/.test(length) && Number(length)>limit){await response.body?.cancel().catch(()=>{});throw Error('Google token response too large');}
  const reader=response.body?.getReader();if(!reader)throw Error('Empty Google token response');
  const decoder=new TextDecoder('utf8',{fatal:true});let size=0,text='';
  try{for(;;){const next=await reader.read();if(next.done)break;size+=next.value.byteLength;if(size>limit)throw Error('Google token response too large');text+=decoder.decode(next.value,{stream:true});}text+=decoder.decode();}
  catch(error){await reader.cancel().catch(()=>{});throw error;}finally{reader.releaseLock();}
  return strictJSON(text);
}
function joseBytes(value,{empty=false}={}) {
  if(typeof value!=='string' || (!empty&&!value) || !/^[A-Za-z0-9_-]*$/.test(value))throw Error('Invalid JOSE encoding');
  const bytes=Buffer.from(value,'base64url');if(bytes.toString('base64url')!==value)throw Error('Noncanonical JOSE encoding');return bytes;
}
function jwtParts(jwt,{unsecured=false}={}) {
  if(typeof jwt!=='string')throw Error('Invalid JWT');const parts=jwt.split('.');if(parts.length!==3)throw Error('Invalid JWT');
  const header=strictJSON(new TextDecoder('utf8',{fatal:true}).decode(joseBytes(parts[0]))),claims=strictJSON(new TextDecoder('utf8',{fatal:true}).decode(joseBytes(parts[1])));
  if(!header||typeof header!=='object'||Array.isArray(header)||!claims||typeof claims!=='object'||Array.isArray(claims))throw Error('JWT header and claims must be objects');
  if(typeof header.alg!=='string'||header.crit!==undefined||header.b64===false||header.kid!==undefined&&typeof header.kid!=='string'||header.typ!==undefined&&typeof header.typ!=='string'||header.cty!==undefined&&typeof header.cty!=='string')throw Error('Unsupported JOSE header');
  const signature=joseBytes(parts[2],{empty:unsecured&&header.alg==='none'});return{parts,header,claims,signature};
}
function rs256Key(key) {
  if(key?.asymmetricKeyType!=='rsa'||key.asymmetricKeyDetails?.modulusLength<2048)throw Error('RS256 requires an RSA key of at least 2048 bits');return key;
}
function rsaJwk(jwk) {
  const key=rs256Key(createPublicKey({key:jwk,format:'jwk'})),exported=key.export({format:'jwk'});
  if(exported.n!==jwk.n||exported.e!==jwk.e)throw Error('Invalid RSA JWK integer encoding');
  if(jwk.x5c!==undefined){
    if(!Array.isArray(jwk.x5c)||!jwk.x5c.length)throw Error('Invalid certificate chain');
    const certificates=jwk.x5c.map(value=>{if(typeof value!=='string'||!value||Buffer.from(value,'base64').toString('base64')!==value)throw Error('Invalid certificate encoding');return new X509Certificate(Buffer.from(value,'base64'))});
    if(!certificates[0].publicKey.export({format:'der',type:'spki'}).equals(key.export({format:'der',type:'spki'})))throw Error('Certificate does not match JWK');
  }
  return key;
}
export const NOW = 1795680000;
export function config(origin = 'https://corpo.dev', now = NOW, profile='oauth21') {
  const features=authorizationProfile(profile);
  return {profile,features,issuer:origin,resource:origin+'/mcp',resourceMetadata:origin+'/.well-known/oauth-protected-resource/mcp',
    scopes:features.scopes.join(' '),mcpVersion:'2025-11-25',googleClientId:'corpo-google-client.apps.googleusercontent.com',googleAuthorization:'https://accounts.google.com/o/oauth2/v2/auth',
    googleToken:'https://oauth2.googleapis.com/token',googleCallback:origin+'/login/google/callback',now};
}
function privateSQLiteFile(path,{create=false}={}){
  if(path===':memory:')return;
  if(typeof path!=='string'||!path)throw Error('SQLite storage requires a filename or :memory:');
  if(!create){try{lstatSync(path);}catch(error){if(error.code==='ENOENT')return;throw error;}}
  let fd;
  try{
    if(create){try{fd=openSync(path,fsConstants.O_CREAT|fsConstants.O_EXCL|fsConstants.O_RDWR|(fsConstants.O_NOFOLLOW||0),0o600);}catch(error){if(error.code!=='EEXIST')throw error;}}
    if(fd===undefined){const info=lstatSync(path);if(!info.isFile()||info.isSymbolicLink())throw Error('SQLite storage must be a regular non-symlink file');fd=openSync(path,fsConstants.O_RDWR|(fsConstants.O_NOFOLLOW||0));}
    const info=fstatSync(fd);if(!info.isFile()||typeof process.getuid==='function'&&info.uid!==process.getuid())throw Error('SQLite storage must belong to the service user');
    fchmodSync(fd,0o600);if((fstatSync(fd).mode&0o077)!==0)throw Error('SQLite storage permissions are not private');
  }finally{if(fd!==undefined)closeSync(fd);}
}
function openPrivateSQLite(path){
  privateSQLiteFile(path,{create:true});
  if(path!==':memory:')for(const suffix of ['-wal','-shm','-journal'])privateSQLiteFile(path+suffix);
  const db=new DatabaseSync(path);
  try{
    db.exec('PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA busy_timeout=5000');
    db.exec('CREATE TABLE IF NOT EXISTS records (namespace TEXT, key TEXT, version INTEGER NOT NULL, value TEXT NOT NULL, PRIMARY KEY(namespace,key))');
    // Enforce one confidential client per secret atomically, including concurrent registrations.
    // Existing duplicate hashes fail initialization rather than silently repairing ownership.
    db.exec("CREATE UNIQUE INDEX IF NOT EXISTS clients_unique_secret_hash ON records(json_extract(value,'$.client_secret_hash')) WHERE namespace='clients' AND json_type(value,'$.client_secret_hash')='text'");
    if(path!==':memory:')for(const suffix of ['-wal','-shm','-journal'])privateSQLiteFile(path+suffix);
    return db;
  }catch(error){db.close();throw error;}
}
export class Adapters {
  constructor({authenticationProcessor=null,record=true,database=':memory:',accountDatabase=null,now=null,liveGoogle=false,keyDirectory=null,authTimeAvailable=false,googleAuthTime=null,onResponse=()=>{},onExpired=()=>{},onAudit=()=>{},onFailure=()=>{}}={}) {
    if(authenticationProcessor!==null&&(!authenticationProcessor||typeof authenticationProcessor.start!=='function'||typeof authenticationProcessor.complete!=='function'))throw Error('Authentication processor needs start and complete');
    this.authenticationProcessor=authenticationProcessor;
    this.db=openPrivateSQLite(database);
    try{this.accountDb=accountDatabase?openPrivateSQLite(accountDatabase):this.db;}catch(error){this.db.close();throw error;}
    this.record=record;this.time=NOW; this.now=now || (()=>this.time); this.liveGoogle=liveGoogle; this.onResponse=onResponse; this.onExpired=onExpired;this.onAudit=onAudit;this.onFailure=onFailure;
    this.authTimeAvailable=authTimeAvailable===true;this.googleAuthTime=googleAuthTime===null?this.now():googleAuthTime;
    this.documents=new Map();this.googleCodes=new Map(); this.effects=[]; this.responses=[];
    this.keys={};
    for(const ref of (liveGoogle?['corpo']:['google','corpo'])) {
      let privateKey;
      const path=keyDirectory && `${keyDirectory}/${ref}.pem`;
      if(path && existsSync(path)) privateKey=createPrivateKey(readFileSync(path));
      else {
        privateKey=generateKeyPairSync('rsa',{modulusLength:2048}).privateKey;
        if(path) {mkdirSync(keyDirectory,{recursive:true}); writeFileSync(path,privateKey.export({type:'pkcs8',format:'pem'}),{mode:0o600});}
      }
      this.keys[ref]={privateKey,publicKey:createPublicKey(privateKey)};
    }
    this.signingKeys=new SigningKeys({directory:keyDirectory,legacy:this.keys.corpo.privateKey,now:this.now()});delete this.keys.corpo;
    // es256-signing: the issuer's P-256 key, kept beside the RSA keys (mode 0600) so ES256 tokens verify across restarts;
    // published in /jwks only when the profile offers ES256. Without a key directory it lives for the process.
    const ecPath=keyDirectory&&`${keyDirectory}/es256.pem`;let ecPrivate;
    if(ecPath&&existsSync(ecPath))ecPrivate=createPrivateKey(readFileSync(ecPath));
    else{ecPrivate=generateKeyPairSync('ec',{namedCurve:'prime256v1'}).privateKey;if(ecPath){mkdirSync(keyDirectory,{recursive:true});writeFileSync(ecPath,ecPrivate.export({type:'pkcs8',format:'pem'}),{mode:0o600,flag:'wx'})}}
    const ec={kid:'corpo-es256-'+createHash('sha256').update(createPublicKey(ecPrivate).export({format:'der',type:'spki'})).digest('base64url').slice(0,12),privateKey:ecPrivate,publicKey:createPublicKey(ecPrivate)};
    this.signingKeys.ec=ec;this.signingKeys.ecJWKS=()=>[{...ec.publicKey.export({format:'jwk'}),kid:ec.kid,alg:'ES256',use:'sig'}];
  }
  jwt(ref,claims,type='JWT') {
    const message=b64(JSON.stringify({alg:'RS256',typ:type,kid:ref==='corpo'?this.signingKeys.current:ref+'-1'}))+'.'+b64(JSON.stringify(claims));
    const key=rs256Key(ref==='corpo'?this.signingKeys.keys.get(this.signingKeys.current)?.privateKey:this.keys[ref]?.privateKey);
    return message+'.'+sign('RSA-SHA256',Buffer.from(message),{key,padding:constants.RSA_PKCS1_PADDING}).toString('base64url');
  }
  async verifyJWT(ref,jwt,{signal}={}) {
    try {
      const {parts,header,claims,signature}=jwtParts(jwt);if(header.alg!=='RS256')return {valid:false};
      let key=ref==='corpo'?this.signingKeys.keys.get(header.kid)?.publicKey:this.keys[ref]?.publicKey;if(!key&&!(ref==='google'&&this.liveGoogle))return {valid:false};
      if(ref==='google' && this.liveGoogle) {
        // Key retrieval is mechanical; issuer/audience/nonce/expiry checks belong to the chart.
        const url='https://www.googleapis.com/oauth2/v3/certs';let document=await fetchDocument(url,{signal}),jwks=document.body;
        const match=k=>k.kid===header.kid&&k.kty==='RSA'&&(!k.alg||k.alg==='RS256')&&(!k.use||k.use==='sig')&&(!k.key_ops||Array.isArray(k.key_ops)&&k.key_ops.includes('verify'));
        let jwk=document.status===200&&Array.isArray(jwks?.keys)?jwks.keys.find(match):null;
        if(!jwk){document=await fetchDocument(url,{forceRefresh:true,signal});jwks=document.body;jwk=document.status===200&&Array.isArray(jwks?.keys)?jwks.keys.find(match):null}
        if(!jwk)return {valid:false};key=rsaJwk(jwk);
      }
      if(!verify('RSA-SHA256',Buffer.from(parts[0]+'.'+parts[1]),{key:rs256Key(key),padding:constants.RSA_PKCS1_PADDING},signature))return {valid:false};
      return {valid:true,header,claims};
    } catch {return {valid:false};}
  }
  issueGoogleCode(nonce,overrides={},challenge=null,{authorization=null,authTimeAvailable=this.authTimeAvailable}={}) {
    const code=random();
    let requested=false;try{const request=authorization instanceof URL?authorization:new URL(authorization);requested=JSON.parse(request.searchParams.get('claims'))?.id_token?.auth_time?.essential===true}catch{}
    this.googleCodes.set(code,{challenge,idToken:this.jwt('google',{iss:'https://accounts.google.com',sub:'google-user-123',aud:config().googleClientId,nonce,...(requested&&authTimeAvailable===true?{auth_time:this.googleAuthTime}:{}),iat:this.now(),exp:this.now()+300,...overrides})});
    return code;
  }
  async perform(type,event,d,session,options={}) {return expectedReply(event,d,await this.performEffect(type,event,d,session,options));}
  async performEffect(type,event,d,session,{signal}={}) {
    signal?.throwIfAborted();
    if(this.record)this.effects.push({type,event,session:String(session),data:structuredClone(d)});
    if(type==='urn:corpo:authentication'){
      if(!this.authenticationProcessor)throw Error('Trusted authentication processor is not configured');
      const operation=event==='authentication.start'?'start':event==='authentication.complete'?'complete':null;
      if(!operation)throw Error('Unknown authentication operation');
      const result=await this.authenticationProcessor[operation](structuredClone(d),{signal});
      return [operation==='start'?'authentication.started':'authentication.completed',structuredClone(result)];
    }
    if(type==='urn:corpo:http') {
      if(event==='http.response') {if(this.record)this.responses.push(d);this.onResponse(d);return null;}
      if(event==='http.expired') {this.onExpired(d);return null;}
      if(event==='http.request-object')return ['http.request-object.ok',this.documents.get(d.url)||await fetchDocument(d.url,{representation:'request-object',signal})];
      if(event==='http.uris')return ['http.uris.ok',parseURIs(d.uris)];
      if(event==='http.document.forget'){forgetClientMetadata(d.url,d.clientPolicy);return ['http.document.forget.ok',{}];}
      if(event==='http.document')return ['http.documented',this.documents.get(d.url) || await fetchDocument(d.url,{...(d.clientPolicy?clientMetadataFetchOptions(d.url,d.clientPolicy):{}),...(d.representation?{representation:d.representation}:{}),signal})];
      if(event==='http.fetch') {
        if(this.liveGoogle) {
          // A credential reference is a capability bound to this provider's
          // token endpoint, not permission to forward a secret to any URL.
          if(d.url!=='https://oauth2.googleapis.com/token' || d.method!=='POST' || d.credentialRef!=='google-client-secret')throw Error('Invalid Google credential destination');
          const form={...d.form,client_secret:process.env.GOOGLE_CLIENT_SECRET};
          if(!form.client_secret) throw Error('GOOGLE_CLIENT_SECRET is required');
          const callerSignal=arguments[4]?.signal,timeout=AbortSignal.timeout(10000);
          const r=await fetch(d.url,{method:d.method,redirect:'manual',headers:{'Content-Type':'application/x-www-form-urlencoded',Accept:'application/json'},body:new URLSearchParams(form),signal:callerSignal?AbortSignal.any([callerSignal,timeout]):timeout});
          return ['http.fetched',{status:r.status,body:await tokenJSON(r)}];
        }
        const record=this.googleCodes.get(d.form.code);this.googleCodes.delete(d.form.code);
        const id_token=record && (!record.challenge || hash(d.form.code_verifier)===record.challenge)?record.idToken:null;
        return ['http.fetched',id_token?{status:200,body:{id_token,access_token:'google-fixture-'+random(),token_type:'Bearer',expires_in:300}}:{status:400,body:{error:'invalid_grant'}}];
      }
    }
    if(type==='urn:corpo:audit'){await this.onAudit({event,...d,session:String(session)});return ['compatibility.applied.ok',{}];}
    if(type==='urn:corpo:clock' && event==='now')return ['now.ok',{seconds:this.now()}];
    if(type==='urn:corpo:crypto') {
      if(event==='oidc-hash')return ['oidc-hash.ok',{digest:createHash('sha256').update(d.value).digest().subarray(0,16).toString('base64url')}];
      if(event==='jwt-decode'){try{const {parts,header,claims}=jwtParts(d.jwt,{unsecured:true});return ['jwt-decode.ok',{valid:true,header,claims,unsecured:parts[2]===''}]}catch{return ['jwt-decode.ok',{valid:false}]}}
      if(event==='request-signature'&&d.algorithm==='ES256'){try{const {parts,header,signature}=jwtParts(d.jwt);return ['request-signature.ok',{valid:header.alg==='ES256'&&es256ValidJWK(d.jwk,parts[0]+'.'+parts[1],signature)}]}catch{return ['request-signature.ok',{valid:false}]}}
      if(event==='request-signature'){try{const {parts,header,signature}=jwtParts(d.jwt),key=rsaJwk(d.jwk);const valid=header.alg==='RS256'&&verify('RSA-SHA256',Buffer.from(parts[0]+'.'+parts[1]),{key,padding:constants.RSA_PKCS1_PADDING},signature);return ['request-signature.ok',{valid}]}catch{return ['request-signature.ok',{valid:false}]}}
      if(event==='mac-signature')return['mac-signature.ok',{valid:typeof d.secret==='string'&&d.secret.length>0&&await macVerify(d.secret,d.jwt)}];
      if(event==='key-status')return ['key-status.ok',this.signingKeys.status()];
      if(event==='key-maintain')return ['key-maintain.ok',this.signingKeys.maintain(d)];
      if(event==='random') return ['random.ok',{values:Array.from({length:d.count},random)}];
      if(event==='hash') return ['hash.ok',{digest:hash(d.value)}];
      if(event==='select-key') return ['select-key.ok',selectKey(d)];
      if(event==='public-key-set') return ['public-key-set.ok',{valid:publicKeySet(d.jwks,{ec:d.ec===true,ecSignatures:d.ecSignatures===true})}];
      if(event==='jwk-thumbprint') return ['jwk-thumbprint.ok',await jwkThumbprint(d.jwk,hash)];
      if(event==='image-check') return ['image-check.ok',{valid:imageValid(d)}];
      if(event==='secret-strength') return ['secret-strength.ok',{strong:secretStrong(d)}];
      // es256-signing: only the issuer's own key signs ES256; an ES256 request for another key is refused, never signed RS256.
      if(event==='sign'&&d.algorithm==='ES256'){if(d.keyRef!=='corpo')throw Error('No ES256 key for '+d.keyRef);return ['sign.ok',{jwt:await es256JWT(this.signingKeys.ec.privateKey,{typ:d.type||'JWT',kid:this.signingKeys.ec.kid},d.claims)}]}
      if(event==='sign') return ['sign.ok',{jwt:this.jwt(d.keyRef,d.claims,d.type)}];
      if(event==='verify'&&d.algorithm==='ES256'){try{const {parts,header,claims,signature}=jwtParts(d.jwt);const valid=d.keyRef==='corpo'&&header.alg==='ES256'&&header.kid===this.signingKeys.ec.kid&&es256Valid(this.signingKeys.ec.publicKey,parts[0]+'.'+parts[1],signature);return ['verify.ok',valid?{valid:true,header,claims}:{valid:false}]}catch{return ['verify.ok',{valid:false}]}}
      if(event==='verify') return ['verify.ok',await this.verifyJWT(d.keyRef,d.jwt,{signal})];
      // OIDC Core 10.2: JWE. The decryption key lives for the process; a server has no Self-Issued OP device key.
      if(event==='encrypt'||event==='decrypt'||event==='mac-sign'){await this.encryptionReady();return joseEffect(event,d,this.encryptionKeys);}
    }
    if(type==='urn:corpo:store') {
      const db=d.namespace==='identities'?this.accountDb:this.db;
      // Expired authentication budgets, and the replay windows of jti values, DPoP nonces and attestation challenges (draft-ietf-oauth-attestation-based-client-auth-12 12.1: deleted once past their window).
      if(event==='collect-budget'){const r=db.prepare("DELETE FROM records WHERE namespace IN ('auth-budget','client-assertions','dpop-proofs','grant-assertions','attestation-challenges','dpop-nonces') AND json_extract(value,'$.expires')<=?").run(d.now);return ['collect-budget.ok',{removed:r.changes}];}
      if(event==='list'){
        if(d.namespace!=='families'||typeof d.subject!=='string'||!d.subject||!Number.isInteger(d.limit)||d.limit<1||d.limit>1000||(d.cursor!==undefined&&typeof d.cursor!=='string'))throw Error('Invalid subject-scoped grant list');
        const rows=db.prepare("SELECT key,version,value FROM records WHERE namespace='families' AND json_extract(value,'$.subject')=? AND key>? ORDER BY key LIMIT ?").all(d.subject,d.cursor??'',d.limit+1);
        return ['list.ok',{items:rows.slice(0,d.limit).map(row=>({key:row.key,version:row.version,value:JSON.parse(row.value)})),truncated:rows.length>d.limit,nextCursor:rows.length>d.limit?rows[d.limit-1].key:''}];
      }
      if(event==='get') {
        const row=db.prepare('SELECT version,value FROM records WHERE namespace=? AND key=?').get(d.namespace,d.key);
        return ['get.ok',row?{found:true,version:row.version,value:JSON.parse(row.value)}:{found:false}];
      }
      if(event==='insert') {
        const r=db.prepare('INSERT OR IGNORE INTO records VALUES (?,?,1,?)').run(d.namespace,d.key,JSON.stringify(d.value));
        return ['insert.ok',{inserted:r.changes===1}];
      }
      if(event==='put') {db.prepare('INSERT INTO records VALUES (?,?,1,?) ON CONFLICT(namespace,key) DO UPDATE SET value=excluded.value,version=version+1').run(d.namespace,d.key,JSON.stringify(d.value));return ['put.ok',{}];}
      if(event==='revoke-client-families'){const r=db.prepare("UPDATE records SET value=json_set(value,'$.revoked',json('true')),version=version+1 WHERE namespace='families' AND json_extract(value,'$.client_id')=? AND coalesce(json_extract(value,'$.revoked'),0)=0").run(d.clientId);return ['revoke-client-families.ok',{revoked:r.changes}];}
      if(event==='cas') {
        const r=db.prepare('UPDATE records SET value=?, version=version+1 WHERE namespace=? AND key=? AND version=?').run(JSON.stringify(d.value),d.namespace,d.key,d.version);
        return ['cas.ok',{updated:r.changes===1}];
      }
    }
    throw Error(`Unknown effect ${type}:${event}`);
  }
  async encryptionReady(){if(!this.encryptionKeys){const keys=new EncryptionKeyring();keys.set('corpo','corpo-enc-1',(await generateEncryptionKey('RSA')).privateJwk);keys.setSecret('corpo-codes','codes-1',random()+random());this.encryptionKeys??=keys;}}
  async encryptionJWKS(){await this.encryptionReady();return this.encryptionKeys.jwks('corpo');}
  close(){if(this.accountDb!==this.db)this.accountDb.close();this.db.close();}
}
