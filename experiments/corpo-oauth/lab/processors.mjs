// The lab's I/O processors: every message of the processor contract
// (contracts/messages.xsd), on WebCrypto and the lab's simulated network, for a
// browser and for Node's tests alike. One instance serves one provider.
//
//   http      a fetch goes over world.fetch; a document is fetched the same way
//   crypto    RS256 with the unsafe fixture keys; "google" verifies with the
//             upstream provider's JWKS, fetched over the network
//   store     an in-memory table with versions, compare-and-swap and the unique
//             client secret, as the SQLite store keeps them
//   clock     the world's simulated time
//   authentication   the lab's login page (world.login), when the provider
//             authenticates its users itself rather than at an upstream provider
import {hash,oidcHash,importKeyPair,importPublicJWK,signJWT,parts,verifySignature,importES256,signES256JWT,verifyES256} from './crypto.mjs';
import {unsafeFixtureKeys} from '../testing/unsafe-fixture-keys.mjs';
import {EncryptionKeyring,joseEffect,rsaPrivateJWK,macVerify} from '../protocol/jose-encryption.mjs';
import {expectedReply} from '../protocol/jwt-expect.mjs';
import {jwkThumbprint,publicKeySet,selectKey} from '../protocol/jwk.mjs';
import {parseURIs} from '../protocol/uri.mjs';
import {imageValid,secretStrong} from '../protocol/bytes.mjs';

export const labEffects=Object.freeze({
  'urn:corpo:authentication':['authentication.start','authentication.complete'],
  'urn:corpo:http':['http.response','http.expired','http.request-object','http.document','http.document.forget','http.fetch','http.uris'],
  'urn:corpo:crypto':['oidc-hash','jwt-decode','request-signature','mac-signature','key-status','key-maintain','random','hash','jwk-thumbprint','select-key','public-key-set','image-check','secret-strength','sign','verify','encrypt','decrypt','public-key','mac-sign'],
  'urn:corpo:store':['collect-budget','list','get','insert','put','cas','revoke-client-families'],
  'urn:corpo:clock':['now'],
  'urn:corpo:audit':['compatibility.applied'],
  'urn:corpo:client':['client.request'],
  'urn:corpo:platform':['capabilities','open','listen','close','stdio','post-message','storage','socket-open','socket-send','socket-close'],
});
const copy=value=>value===undefined?undefined:structuredClone(value);
const fixtureKeys=new Map();
async function fixtureKey(name){if(!fixtureKeys.has(name))fixtureKeys.set(name,importKeyPair(unsafeFixtureKeys[name]));return fixtureKeys.get(name)}

export class LabProcessors {
  /** options: {world, name, seed, hooks:{onResponse,onExpired,onAudit,onFailure},
      upstream:{issuer, jwks, credential:{client_id,client_secret}} | null} */
  static async create(options) {
    const processors=new LabProcessors(options);
    processors.keys=new Map([['corpo-1',{...await fixtureKey('corpo')}]]);
    // OIDC Core 10.2: the provider's decryption key, and a Self-Issued OP's device key (OIDC Core 7).
    processors.encryptionKeys=new EncryptionKeyring();processors.encryptionKeys.set('corpo','corpo-enc-1',await rsaPrivateJWK(unsafeFixtureKeys.encryption));
    // RFC 7636 7.2: the key that seals stateless authorization codes, the provider's alone.
    processors.encryptionKeys.setSecret('corpo-codes','codes-1',[...globalThis.crypto.getRandomValues(new Uint8Array(32))].map(b=>b.toString(16).padStart(2,'0')).join(''));
    processors.selfIssued=await fixtureKey('self-issued');
    // es256-signing: the issuer's P-256 key; a client party's own key (clientKey,
    // {privateKey, kid}) signs its private_key_jwt assertions (keyRef 'client').
    processors.ecKey={kid:'corpo-es256-1',...await importES256(unsafeFixtureKeys.es256)};processors.clientKey=null;
    return processors;
  }
  constructor({world,name,seed=name,hooks={},upstream=null,platform=null}) {
    this.world=world;this.name=name;this.platform=platform;this.seed=String(seed);this.counter=0;this.hooks=hooks;this.upstream=upstream;
    this.records=new Map();this.current='corpo-1';this.created=world.now();this.rotation=0;
    this.upstreamKeys=null;this.effects=[];this.authentications=new Map();
  }
  /** Synchronous, unguessable enough for a simulation, and reproducible from the seed. */
  random(){let h=2166136261;const text=this.seed+'\0'+(++this.counter);for(let i=0;i<text.length;i++){h^=text.charCodeAt(i);h=Math.imul(h,16777619)}let out='',x=h>>>0;for(let i=0;i<43;i++){x^=x<<13;x^=x>>>17;x^=x<<5;x>>>=0;out+='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_'[x&63]}return out}
  get signingKeys(){const self=this;return{jwks:()=>[...self.keys].map(([kid,key])=>({...key.jwk,kid,alg:'RS256',use:'sig'})),ecJWKS:()=>[{...self.ecKey.jwk,kid:self.ecKey.kid,alg:'ES256',use:'sig'}],persisted:true}}
  async encryptionJWKS(){return this.encryptionKeys.jwks('corpo')}
  async sign(claims,type='JWT'){const key=this.keys.get(this.current);return signJWT(key.privateKey,{alg:'RS256',typ:type,kid:this.current},claims)}
  async verify(ref,jwt) {
    try{
      const {chunks,header,claims,signature}=parts(jwt);if(header.alg!=='RS256')return{valid:false};
      let key;
      if(ref==='corpo')key=this.keys.get(header.kid)?.publicKey;
      else if(ref==='google'&&this.upstream){
        // The upstream's keys, from its JWKS over the network: a key the cache lacks refetches once.
        if(!this.upstreamKeys||!this.upstreamKeys.has(header.kid))this.upstreamKeys=new Map(await Promise.all(((await this.world.fetch(this.upstream.jwks,{method:'GET',from:this.name})).body?.keys||[]).filter(jwk=>jwk.kty==='RSA').map(async jwk=>[jwk.kid,await importPublicJWK(jwk)])));
        key=this.upstreamKeys.get(header.kid);
      }
      if(!key||!await verifySignature(key,chunks,signature))return{valid:false};
      return{valid:true,header,claims};
    }catch{return{valid:false}}
  }
  async perform(type,event,data,session,{signal}={}) {
    signal?.throwIfAborted();
    if(!labEffects[type]?.includes(event))throw Error('Unknown lab effect '+type+':'+event);
    const request={type,event,session:String(session),data:copy(data)};
    this.effects.push(request);this.world.trace?.({kind:'effect',party:this.name,...copy(request)});
    const result=expectedReply(event,data,await this.receive(type,event,copy(data),session));
    if(result)this.world.trace?.({kind:'reply',party:this.name,type,session:String(session),event:result[0],data:copy(result[1])});
    return copy(result);
  }
  async receive(type,event,d,session) {
    if(type==='urn:corpo:http'){
      if(event==='http.response'){await this.hooks.onResponse?.(copy(d));return null}
      if(event==='http.expired'){await this.hooks.onExpired?.(copy(d));return null}
      if(event==='http.uris')return['http.uris.ok',parseURIs(d.uris)];
      if(event==='http.document.forget')return['http.document.forget.ok',{}];
      if(event==='http.document'||event==='http.request-object'){
        const reply=await this.world.fetch(d.url,{method:'GET',from:this.name});
        // An image (a client's logo) crosses as {type, data} in base64 of its bytes
        // (a lab site serves bytes as a binary string); a JSON array as itself.
        const type=String(Object.entries(reply.headers||{}).find(([k])=>k.toLowerCase()==='content-type')?.[1]||'').split(';')[0].trim().toLowerCase();
        // A Request Object comes as its compact JWT, the text of the response.
        const body=event==='http.request-object'&&typeof reply.body==='string'?reply.body:d.representation==='image'?(typeof reply.body==='string'&&/^image\//.test(type)?{type,data:btoa(reply.body)}:{}):d.representation==='json-array'&&Array.isArray(reply.body)?reply.body:reply.body&&typeof reply.body==='object'&&!Array.isArray(reply.body)?reply.body:{};
        return[event==='http.document'?'http.documented':'http.request-object.ok',{status:reply.status,body}];
      }
      if(event==='http.fetch'){
        const headers={};
        if(d.credentialRef==='google-client-secret'&&this.upstream?.credential){const {client_id,client_secret}=this.upstream.credential;headers.authorization='Basic '+btoa(encodeURIComponent(client_id)+':'+encodeURIComponent(client_secret))}
        const reply=await this.world.fetch(d.url,{method:d.method,headers,form:d.form,from:this.name});
        return['http.fetched',{status:reply.status,body:reply.body&&typeof reply.body==='object'?reply.body:{}}];
      }
    }
    if(type==='urn:corpo:client'&&event==='client.request')return this.clientRequest(d);
    if(type==='urn:corpo:platform'){
      // The platform the client runs on (lab/devices.mjs): an operating system
      // with its browser, loopback interfaces and URI handlers, or a browser
      // window with its messaging and storage.
      if(!this.platform)throw Error('No platform for '+this.name);
      // The session tells a platform with several contexts (a window and its
      // service worker, lab/browser-frontend.mjs) which one asks.
      // Under Node every platform message is checked against its contract (testing/lab-contracts.mjs).
      const contracts=globalThis.process?.versions?.node?await import('../testing/lab-contracts.mjs'):null;
      contracts?.check(type,event,d);
      const reply=await this.platform.perform(event,d,String(session));
      contracts?.check(type,reply[0],reply[1]);
      return reply;
    }
    if(type==='urn:corpo:authentication'){
      if(event==='authentication.start'){
        this.authentications.set(d.state,copy(d));
        return['authentication.started',{state:d.state,redirect_uri:this.world.loginPage(this.name,d.state)}];
      }
      if(event==='authentication.complete'){
        const identity=this.world.redeemLogin(this.name,d.callback?.code,d.state);
        if(!identity||!this.authentications.has(d.state))return['authentication.completed',{ok:false,error:'access_denied'}];
        const transaction=this.authentications.get(d.state);this.authentications.delete(d.state);
        return['authentication.completed',{ok:true,issuer:transaction.issuer,subject:identity.subject,auth_time:identity.auth_time,reauthenticated:true,...(identity.profile?{profile:identity.profile}:{})}];
      }
    }
    if(type==='urn:corpo:audit'){await this.hooks.onAudit?.({event,...copy(d),session:String(session)});return['compatibility.applied.ok',{}]}
    if(type==='urn:corpo:clock')return['now.ok',{seconds:this.world.now()}];
    if(type==='urn:corpo:crypto'){
      if(event==='oidc-hash')return['oidc-hash.ok',{digest:await oidcHash(d.value)}];
      if(event==='jwt-decode'){try{const {chunks,header,claims}=parts(d.jwt,{unsecured:true});return['jwt-decode.ok',{valid:true,header,claims,unsecured:chunks[2]===''}]}catch{return['jwt-decode.ok',{valid:false}]}}
      if(event==='request-signature'&&d.algorithm==='ES256'){try{const {chunks,header,signature}=parts(d.jwt);return['request-signature.ok',{valid:header.alg==='ES256'&&await verifyES256(d.jwk,chunks,signature)}]}catch{return['request-signature.ok',{valid:false}]}}
      if(event==='request-signature'){try{const {chunks,header,signature}=parts(d.jwt);return['request-signature.ok',{valid:header.alg==='RS256'&&await verifySignature(await importPublicJWK(d.jwk),chunks,signature)}]}catch{return['request-signature.ok',{valid:false}]}}
      if(event==='mac-signature')return['mac-signature.ok',{valid:typeof d.secret==='string'&&d.secret.length>0&&await macVerify(d.secret,d.jwt)}];
      if(event==='key-status')return['key-status.ok',{created:this.created,current:this.current}];
      if(event==='key-maintain'){
        if(d.rotate){const old=this.keys.get(this.current);old.retiredAt=d.now;this.current='fixture-rotation-'+(++this.rotation);this.created=d.now;this.keys.set(this.current,{...await fixtureKey('rotation')})}
        for(const [kid,key] of this.keys)if(kid!==this.current&&key.retiredAt+d.retainSeconds<=d.now)this.keys.delete(kid);
        return['key-maintain.ok',{created:this.created,current:this.current}];
      }
      if(event==='random')return['random.ok',{values:Array.from({length:d.count},()=>this.random())}];
      if(event==='hash')return['hash.ok',{digest:await hash(d.value)}];
      if(event==='select-key')return['select-key.ok',selectKey(d)];
      if(event==='public-key-set')return['public-key-set.ok',{valid:publicKeySet(d.jwks,{ec:d.ec===true,ecSignatures:d.ecSignatures===true})}];
      if(event==='jwk-thumbprint')return['jwk-thumbprint.ok',await jwkThumbprint(d.jwk,hash)];
      if(event==='image-check')return['image-check.ok',{valid:imageValid(d)}];
      if(event==='secret-strength')return['secret-strength.ok',{strong:secretStrong(d)}];
      if(event==='sign'&&d.keyRef==='self-issued')return['sign.ok',{jwt:await signJWT(this.selfIssued.privateKey,{alg:'RS256',typ:d.type},d.claims)}];
      // A client instance's own key (instanceKey, {privateKey, jwk}): its DPoP proofs carry the public key in their header (RFC 9449 4.2); its attestation PoP JWTs do not.
      // A party may hold one instance key per server (instanceKeys, by the origin of the proof's htu or aud; draft 12.5).
      if(event==='sign'&&d.keyRef==='instance'){let audience='';try{audience=new URL(d.claims.htu||(Array.isArray(d.claims.aud)?d.claims.aud[0]:d.claims.aud)).origin}catch{}const key=this.instanceKeys?.get(audience)||this.instanceKey;if(!key)throw Error('This party holds no instance key');return['sign.ok',{jwt:await signJWT(key.privateKey,{alg:'RS256',typ:d.type,...(d.type==='dpop+jwt'?{jwk:key.jwk}:{})},d.claims)}]}
      if(event==='sign'&&d.keyRef==='client'){if(!this.clientKey)throw Error('This party holds no client key');return['sign.ok',{jwt:await signJWT(this.clientKey.privateKey,{alg:'RS256',typ:d.type,kid:this.clientKey.kid},d.claims)}]}
      if(event==='sign'&&d.algorithm==='ES256'&&d.keyRef==='corpo')return['sign.ok',{jwt:await signES256JWT(this.ecKey,{typ:d.type,kid:this.ecKey.kid},d.claims)}];
      if(event==='sign')return['sign.ok',{jwt:await this.sign(d.claims,d.type)}];
      if(['encrypt','decrypt','public-key','mac-sign'].includes(event))return joseEffect(event,d,this.encryptionKeys,{'self-issued':this.selfIssued.jwk});
      if(event==='verify'&&d.algorithm==='ES256'){try{const {chunks,header,claims,signature}=parts(d.jwt);return['verify.ok',d.keyRef==='corpo'&&header.alg==='ES256'&&header.kid===this.ecKey.kid&&await verifyES256(this.ecKey.jwk,chunks,signature)?{valid:true,header,claims}:{valid:false}]}catch{return['verify.ok',{valid:false}]}}
      if(event==='verify')return['verify.ok',await this.verify(d.keyRef,d.jwt)];
    }
    if(type==='urn:corpo:store')return this.store(event,d);
    throw Error('Unhandled lab effect '+type+':'+event);
  }
  /** A client's request (contracts/messages.xsd, client.request): HTTPS only, the
      certificate chain checked before anything is sent (RFC 6750 5.3, RFC 8414 6,
      RFC 9728 7.3), internal addresses refused for URLs that came from untrusted
      metadata (public: true; RFC 9728 7.7), and at most one credential: a bearer
      token in the Authorization header, the form-encoded content or the query
      (RFC 6750 2), or client_secret_basic. A refusal is a response of status 0
      that says why; the request never leaves the client. */
  async clientRequest(d) {
    const refused=reason=>{this.world.trace?.({kind:'client-refused',party:this.name,url:d.url,reason});return['client.response',{status:0,refused:reason,body:{}}]};
    let target;try{target=new URL(d.url)}catch{return refused('not a URL')}
    if(target.protocol!=='https:')return refused('not https');
    if(d.public&&this.world.isInternal?.(this.world.resolve(target.hostname)))return refused('internal address '+this.world.resolve(target.hostname));
    if(d.bearer!==undefined&&d.basic!==undefined)throw Error('One credential per request');
    const headers={};let form=d.form||null;
    if(d.bearer!==undefined){
      const where=d.bearerIn||'header';
      if(where==='header')headers.authorization='Bearer '+d.bearer;
      else if(where==='body'){
        // RFC 6750 2.2: single-part form content, ASCII only, a method with defined content semantics (never GET).
        if(d.method==='GET'||!form||d.json)throw Error('The form-encoded method needs form content and a method other than GET');
        form={...form,access_token:d.bearer};
        if(/[^\x00-\x7f]/.test(new URLSearchParams(form).toString()+Object.values(form).join('')))throw Error('Form-encoded content must be ASCII');
      }
      else if(where==='query'){target.searchParams.append('access_token',d.bearer);headers['cache-control']='no-store'}
      else throw Error('Unknown bearer method '+where);
    }
    if(d.basic!==undefined)headers.authorization='Basic '+btoa(encodeURIComponent(d.basic.client_id)+':'+encodeURIComponent(d.basic.client_secret));
    // A DPoP-bound token goes with the DPoP scheme (RFC 9449 7.1); the proofs as their headers.
    if(d.dpop!==undefined){if(headers.authorization?.startsWith('Bearer '))headers.authorization='DPoP '+d.bearer;headers.dpop=d.dpop}
    if(d.clientAttestation!==undefined)headers['oauth-client-attestation']=d.clientAttestation;
    if(d.clientAttestationPoP!==undefined)headers['oauth-client-attestation-pop']=d.clientAttestationPoP;
    let reply;
    try{reply=await this.world.fetch(target.href,{method:d.method,headers,form,json:d.json||null,from:this.name,verify:true})}
    catch(error){if(error.tls)return refused('TLS: '+error.tls);throw error}
    const challenge=reply.headers?.['WWW-Authenticate']||reply.headers?.['www-authenticate'];
    const contentType=reply.headers?.['Content-Type']||reply.headers?.['content-type'];
    const dpopNonce=reply.headers?.['DPoP-Nonce']||reply.headers?.['dpop-nonce'],attestationChallenge=reply.headers?.['OAuth-Client-Attestation-Challenge']||reply.headers?.['oauth-client-attestation-challenge'];
    const object=reply.body&&typeof reply.body==='object'&&!Array.isArray(reply.body);
    return['client.response',{status:reply.status,...(challenge?{challenge}:{}),...(typeof dpopNonce==='string'?{dpopNonce}:{}),...(typeof attestationChallenge==='string'?{attestationChallenge}:{}),...(contentType?{contentType}:{}),...(!object&&typeof reply.body==='string'&&reply.body?{text:reply.body}:{}),body:object?reply.body:{}}];
  }
  store(event,d) {
    const key=JSON.stringify([d.namespace,d.key]),record=this.records.get(key);
    const secretCollision=()=>d.namespace==='clients'&&typeof d.value?.client_secret_hash==='string'&&[...this.records].some(([other,r])=>other!==key&&JSON.parse(other)[0]==='clients'&&r.value?.client_secret_hash===d.value.client_secret_hash);
    if(event==='collect-budget'){let removed=0;for(const [k,v] of this.records)if(['auth-budget','client-assertions','dpop-proofs','grant-assertions','attestation-challenges','dpop-nonces'].includes(JSON.parse(k)[0])&&v.value.expires<=d.now){this.records.delete(k);removed++}return['collect-budget.ok',{removed}]}
    if(event==='list'){
      if(d.namespace!=='families'||typeof d.subject!=='string'||!d.subject||!Number.isInteger(d.limit)||d.limit<1||d.limit>1000||(d.cursor!==undefined&&typeof d.cursor!=='string'))throw Error('Invalid subject-scoped grant list');
      const rows=[...this.records].map(([k,r])=>[JSON.parse(k),r]).filter(([[namespace,id],r])=>namespace==='families'&&r.value.subject===d.subject&&id>(d.cursor??'')).map(([[,id],r])=>({key:id,version:r.version,value:copy(r.value)})).sort((a,b)=>a.key<b.key?-1:a.key>b.key?1:0);
      return['list.ok',{items:rows.slice(0,d.limit),truncated:rows.length>d.limit,nextCursor:rows.length>d.limit?rows[d.limit-1].key:''}];
    }
    if(event==='get')return['get.ok',record?{found:true,version:record.version,value:copy(record.value)}:{found:false}];
    if(event==='insert'){const inserted=!record&&!secretCollision();if(inserted)this.records.set(key,{version:1,value:copy(d.value)});return['insert.ok',{inserted}]}
    if(event==='put'){if(secretCollision())throw Error('Duplicate client secret');this.records.set(key,{version:record?record.version+1:1,value:copy(d.value)});return['put.ok',{}]}
    if(event==='revoke-client-families'){let revoked=0;for(const [k,r] of this.records)if(JSON.parse(k)[0]==='families'&&r.value.client_id===d.clientId&&!r.value.revoked){r.value.revoked=true;r.version++;revoked++}return['revoke-client-families.ok',{revoked}]}
    if(event==='cas'){const updated=record?.version===d.version;if(updated){if(secretCollision())throw Error('Duplicate client secret');this.records.set(key,{version:record.version+1,value:copy(d.value)})}return['cas.ok',{updated}]}
    throw Error('Unhandled store effect '+event);
  }
  close(){}
}
