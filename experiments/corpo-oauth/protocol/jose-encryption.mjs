// JWE (RFC 7516) and JWS by MAC for the OpenID features, on WebCrypto only, so the
// same code runs in the server's processors, the deterministic test processors
// and the lab in a browser. OIDC Core 10: signing and encryption of ID tokens,
// UserInfo responses and Request Objects.
//
//   alg  RSA-OAEP-256   the content key wrapped with the recipient's RSA key
//        ECDH-ES        the content key agreed with the recipient's P-256 key
//                       through an ephemeral key (epk), Concat KDF (RFC 7518 4.6)
//        dir            a key derived from the client_secret (OIDC Core 10.2)
//   enc  A128GCM, A256GCM
//
// Everything here takes and returns plain values (JWKs, strings): no key objects
// cross the processor boundary.

const subtle=globalThis.crypto.subtle;
const encoder=new TextEncoder(),decoder=new TextDecoder('utf8',{fatal:true});

export function base64url(bytes) {
  let text='';for(const byte of new Uint8Array(bytes))text+=String.fromCharCode(byte);
  return btoa(text).replaceAll('+','-').replaceAll('/','_').replace(/=+$/,'');
}
export function fromBase64url(value) {
  if(typeof value!=='string'||!/^[A-Za-z0-9_-]*$/.test(value))throw Error('Invalid JOSE encoding');
  const bytes=Uint8Array.from(atob(value.replaceAll('-','+').replaceAll('_','/')+'==='.slice((value.length+3)%4)),c=>c.charCodeAt(0));
  if(base64url(bytes)!==value)throw Error('Noncanonical JOSE encoding');
  return bytes;
}
const concat=(...parts)=>{const out=new Uint8Array(parts.reduce((n,p)=>n+p.length,0));let at=0;for(const p of parts){out.set(p,at);at+=p.length}return out};
const uint32=n=>new Uint8Array([n>>>24&255,n>>>16&255,n>>>8&255,n&255]);
const lengthPrefixed=bytes=>concat(uint32(bytes.length),bytes);

// Key sizes in bytes. A128CBC-HS256 is OIDC Registration's default enc.
export const contentEncryptions=Object.freeze({A128GCM:16,A256GCM:32,'A128CBC-HS256':32,'A256CBC-HS512':64});
export const keyManagements=Object.freeze(['RSA-OAEP-256','ECDH-ES','dir']);

/** OIDC Core 10.2: the symmetric key for "dir" is the left-most bits of the SHA-2
    hash of the client_secret's UTF-8 octets (SHA-256 for keys of up to 256 bits). */
export async function secretKey(secret,enc) {
  const size=contentEncryptions[enc];if(!size)throw Error('Unsupported content encryption');
  if(typeof secret!=='string'||!secret)throw Error('No client secret');
  // "For keys of 256 or fewer bits, SHA-256 is used; for keys of 257-384 bits,
  // SHA-384 is used; for keys of 385-512 bits, SHA-512 is used."
  const hash=size<=32?'SHA-256':size<=48?'SHA-384':'SHA-512';
  return new Uint8Array(await subtle.digest(hash,encoder.encode(secret))).slice(0,size);
}

/** RFC 7518 4.6.2: Concat KDF over the shared secret Z, for direct key agreement. */
async function concatKDF(z,enc,apu,apv) {
  const bits=contentEncryptions[enc]*8;
  const otherInfo=concat(lengthPrefixed(encoder.encode(enc)),lengthPrefixed(apu),lengthPrefixed(apv),uint32(bits));
  const rounds=[];for(let counter=1;counter<=Math.ceil(bits/256);counter++)rounds.push(new Uint8Array(await subtle.digest('SHA-256',concat(uint32(counter),z,otherInfo))));
  return concat(...rounds).slice(0,bits/8);
}
const ecImport=(jwk,usages)=>subtle.importKey('jwk',{kty:'EC',crv:'P-256',x:jwk.x,y:jwk.y,...(jwk.d?{d:jwk.d}:{})},{name:'ECDH',namedCurve:'P-256'},true,usages);
const rsaImport=(jwk,usages)=>{const {kty,n,e,d,p,q,dp,dq,qi}=jwk;return subtle.importKey('jwk',{kty,n,e,...(d?{d,p,q,dp,dq,qi}:{})},{name:'RSA-OAEP',hash:'SHA-256'},false,usages)};

// RFC 7518 5.2 (AES_CBC_HMAC_SHA2) and 5.3 (AES GCM): content encryption with
// the content encryption key, the protected header's ASCII as additional data.
async function cbcTag(macKey,aad,iv,ciphertext,size) {
  const key=await subtle.importKey('raw',macKey,{name:'HMAC',hash:size===32?'SHA-256':'SHA-512'},false,['sign']);
  const bits=aad.length*8,al=new Uint8Array(8);new DataView(al.buffer).setUint32(0,Math.floor(bits/2**32));new DataView(al.buffer).setUint32(4,bits>>>0);
  return new Uint8Array(await subtle.sign('HMAC',key,concat(aad,iv,ciphertext,al))).slice(0,size/2);
}
async function seal(enc,cek,aad,plaintext,randomBytes) {
  if(enc.endsWith('GCM')){
    const iv=randomBytes(12);
    const sealed=new Uint8Array(await subtle.encrypt({name:'AES-GCM',iv,additionalData:aad,tagLength:128},await subtle.importKey('raw',cek,{name:'AES-GCM'},false,['encrypt']),plaintext));
    return {iv,ciphertext:sealed.slice(0,-16),tag:sealed.slice(-16)};
  }
  const half=cek.length/2,iv=randomBytes(16);
  const ciphertext=new Uint8Array(await subtle.encrypt({name:'AES-CBC',iv},await subtle.importKey('raw',cek.slice(half),{name:'AES-CBC'},false,['encrypt']),plaintext));
  return {iv,ciphertext,tag:await cbcTag(cek.slice(0,half),aad,iv,ciphertext,cek.length)};
}
async function open(enc,cek,aad,{iv,ciphertext,tag}) {
  try{
    if(enc.endsWith('GCM')){
      if(iv.length!==12||tag.length!==16)return null;
      return await subtle.decrypt({name:'AES-GCM',iv,additionalData:aad,tagLength:128},await subtle.importKey('raw',cek,{name:'AES-GCM'},false,['decrypt']),concat(ciphertext,tag));
    }
    const half=cek.length/2,expected=await cbcTag(cek.slice(0,half),aad,iv,ciphertext,cek.length);
    if(iv.length!==16||tag.length!==expected.length||expected.some((byte,index)=>byte!==tag[index]))return null;
    return await subtle.decrypt({name:'AES-CBC',iv},await subtle.importKey('raw',cek.slice(half),{name:'AES-CBC'},false,['decrypt']),ciphertext);
  }catch{return null}
}

/** Encrypt plaintext to a recipient: {alg, enc, jwk (public) | secret, kid?, cty?}.
    Returns the JWE in compact serialization. */
export async function encrypt({alg,enc,jwk,secret,kid,cty},plaintext,{randomBytes=size=>globalThis.crypto.getRandomValues(new Uint8Array(size))}={}) {
  if(!contentEncryptions[enc])throw Error('Unsupported content encryption '+enc);
  const header={alg,enc,...(kid!==undefined?{kid}:{}),...(cty!==undefined?{cty}:{})};
  let cek,encryptedKey=new Uint8Array(0);
  if(alg==='RSA-OAEP-256'){
    if(!jwk||jwk.kty!=='RSA')throw Error('RSA-OAEP-256 needs an RSA key');
    cek=randomBytes(contentEncryptions[enc]);
    encryptedKey=new Uint8Array(await subtle.encrypt({name:'RSA-OAEP'},await rsaImport(jwk,['encrypt']),cek));
  }else if(alg==='ECDH-ES'){
    if(!jwk||jwk.kty!=='EC'||jwk.crv!=='P-256')throw Error('ECDH-ES needs a P-256 key');
    // OIDC Core 10.2: an ephemeral key for the epk Header Parameter.
    const ephemeral=await subtle.generateKey({name:'ECDH',namedCurve:'P-256'},true,['deriveBits']);
    const epk=await subtle.exportKey('jwk',ephemeral.publicKey);header.epk={kty:'EC',crv:'P-256',x:epk.x,y:epk.y};
    const z=new Uint8Array(await subtle.deriveBits({name:'ECDH',public:await ecImport(jwk,[])},ephemeral.privateKey,256));
    cek=await concatKDF(z,enc,new Uint8Array(0),new Uint8Array(0));
  }else if(alg==='dir'){
    cek=await secretKey(secret,enc);
  }else throw Error('Unsupported key management '+alg);
  const protectedHeader=base64url(encoder.encode(JSON.stringify(header)));
  const {iv,ciphertext,tag}=await seal(enc,cek,encoder.encode(protectedHeader),encoder.encode(plaintext),randomBytes);
  return [protectedHeader,base64url(encryptedKey),base64url(iv),base64url(ciphertext),base64url(tag)].join('.');
}

/** RFC 8725 3.4 with SP 800-56A rev. 3, 5.6.2.3.4 (ECC Partial Public-Key
    Validation) for P-256, applied to an ECDH-ES epk before it is used: not the
    point at infinity, both coordinates 32 octets in [0, p-1], on the curve.
    protocol/policy.js has the same check (p256PublicPoint) for registered keys. */
export function validP256Point(jwk) {
  try{
    if(!jwk||jwk.kty!=='EC'||jwk.crv!=='P-256'||jwk.d!==undefined)return false;
    const number=value=>{const bytes=fromBase64url(value);if(bytes.length!==32)throw Error('Not a P-256 coordinate');return BigInt('0x'+[...bytes].map(b=>b.toString(16).padStart(2,'0')).join(''))};
    const x=number(jwk.x),y=number(jwk.y),p=0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn,b=0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604bn;
    if(x>=p||y>=p||x===0n&&y===0n)return false;
    return (y*y)%p===((x*x%p)*x+(p-3n)*x+b)%p;
  }catch{return false}
}
/** The protected header of a compact JWE, or null when it is not one. */
export function jweHeader(jwe) {
  try{
    if(typeof jwe!=='string')return null;const parts=jwe.split('.');if(parts.length!==5)return null;
    const header=JSON.parse(decoder.decode(fromBase64url(parts[0])));
    return header&&typeof header==='object'&&!Array.isArray(header)&&typeof header.alg==='string'&&typeof header.enc==='string'?header:null;
  }catch{return null}
}

/** Decrypt a compact JWE with {jwk (private)} or {secret}. Returns {valid, header,
    plaintext}; valid=false when the JWE does not decrypt (OIDC Core 6.3.1: "MUST
    return an error if decryption fails"). */
export async function decrypt({jwk,secret},jwe) {
  try{
    const header=jweHeader(jwe);if(!header||!contentEncryptions[header.enc])return {valid:false};
    const [protectedHeader,encryptedKey,iv,ciphertext,tag]=jwe.split('.').map((part,index)=>index===0?part:fromBase64url(part));
    let cek;
    if(header.alg==='RSA-OAEP-256'&&jwk?.kty==='RSA')cek=new Uint8Array(await subtle.decrypt({name:'RSA-OAEP'},await rsaImport(jwk,['decrypt']),encryptedKey));
    else if(header.alg==='ECDH-ES'&&jwk?.kty==='EC'&&encryptedKey.length===0&&header.epk?.kty==='EC'&&validP256Point(header.epk)){
      const z=new Uint8Array(await subtle.deriveBits({name:'ECDH',public:await ecImport(header.epk,[])},await ecImport(jwk,['deriveBits']),256));
      cek=await concatKDF(z,header.enc,header.apu?fromBase64url(header.apu):new Uint8Array(0),header.apv?fromBase64url(header.apv):new Uint8Array(0));
    }
    else if(header.alg==='dir'&&secret&&encryptedKey.length===0)cek=await secretKey(secret,header.enc);
    else return {valid:false};
    if(cek.length!==contentEncryptions[header.enc])return {valid:false};
    const plain=await open(header.enc,cek,encoder.encode(protectedHeader),{iv,ciphertext,tag});
    return plain?{valid:true,header,plaintext:decoder.decode(plain)}:{valid:false};
  }catch{return {valid:false}}
}

/** OIDC Core 10.1: a MAC-signed JWS (HS256), keyed by the octets of the UTF-8
    representation of the client_secret. */
export async function macSign(secret,header,claims) {
  const key=await subtle.importKey('raw',encoder.encode(secret),{name:'HMAC',hash:'SHA-256'},false,['sign']);
  const message=base64url(encoder.encode(JSON.stringify({...header,alg:'HS256'})))+'.'+base64url(encoder.encode(JSON.stringify(claims)));
  return message+'.'+base64url(await subtle.sign('HMAC',key,encoder.encode(message)));
}
export async function macVerify(secret,jws) {
  try{
    const parts=jws.split('.');if(parts.length!==3)return false;
    const header=JSON.parse(decoder.decode(fromBase64url(parts[0])));if(header.alg!=='HS256')return false;
    const key=await subtle.importKey('raw',encoder.encode(secret),{name:'HMAC',hash:'SHA-256'},false,['verify']);
    return await subtle.verify('HMAC',key,fromBase64url(parts[2]),encoder.encode(parts[0]+'.'+parts[1]));
  }catch{return false}
}

/** A fresh key pair for tests and the lab: {publicJwk, privateJwk}. */
export async function generateEncryptionKey(kind='RSA') {
  const pair=kind==='EC'?await subtle.generateKey({name:'ECDH',namedCurve:'P-256'},true,['deriveBits']):await subtle.generateKey({name:'RSA-OAEP',modulusLength:2048,publicExponent:new Uint8Array([1,0,1]),hash:'SHA-256'},true,['encrypt','decrypt']);
  const privateJwk=await subtle.exportKey('jwk',pair.privateKey),publicJwk=await subtle.exportKey('jwk',pair.publicKey);
  for(const jwk of [privateJwk,publicJwk]){delete jwk.key_ops;delete jwk.ext;delete jwk.alg}
  return {publicJwk,privateJwk};
}
/** The private JWK of a PKCS#8 RSA PEM, for RSA-OAEP decryption. */
export async function rsaPrivateJWK(pem) {
  const der=Uint8Array.from(atob(pem.replace(/-----[^-]+-----/g,'').replace(/\s+/g,'')),c=>c.charCodeAt(0));
  const key=await subtle.importKey('pkcs8',der,{name:'RSA-OAEP',hash:'SHA-256'},true,['decrypt']);
  const jwk=await subtle.exportKey('jwk',key);delete jwk.key_ops;delete jwk.ext;delete jwk.alg;return jwk;
}
export function publicPart(jwk){return jwk.kty==='EC'?{kty:'EC',crv:jwk.crv,x:jwk.x,y:jwk.y}:{kty:'RSA',n:jwk.n,e:jwk.e}}

/** The decryption keys a processor holds, by key reference ("corpo" for the
    provider; a relying party's own in the lab and the tests), each by kid. A
    rotated key stays until it is retired, so JWEs made to it still decrypt. */
export class EncryptionKeyring {
  constructor(){this.refs=new Map();this.secrets=new Map()}
  set(ref,kid,privateJwk){if(!this.refs.has(ref))this.refs.set(ref,new Map());this.refs.get(ref).set(kid,privateJwk)}
  /** A symmetric key only this processor holds ("dir", RFC 7518 4.5), by reference
      and kid: the provider's own sealed values (stateless authorization codes,
      RFC 7636 7.2), which nobody else can make or read. The last one set is current. */
  setSecret(ref,kid,secret){if(typeof secret!=='string'||secret.length<32)throw Error('A sealing secret needs at least 32 characters');if(!this.secrets.has(ref))this.secrets.set(ref,new Map());this.secrets.get(ref).set(kid,secret);this.secrets.get(ref).current=kid}
  currentSecret(ref){const secrets=this.secrets.get(ref);return secrets?.current!==undefined?{kid:secrets.current,secret:secrets.get(secrets.current)}:null}
  retire(ref,kid){this.refs.get(ref)?.delete(kid)}
  /** The public JWK Set of a reference: use "enc", the key management algorithm. */
  jwks(ref){return [...(this.refs.get(ref)||new Map())].map(([kid,jwk])=>({...publicPart(jwk),kid,use:'enc',alg:jwk.kty==='EC'?'ECDH-ES':'RSA-OAEP-256'}))}
  async decrypt(ref,jwe){
    // A sealed value: only "dir" with the reference's own secret, by its kid.
    if(this.secrets.has(ref)){const header=jweHeader(jwe),secret=header?.alg==='dir'&&typeof header.kid==='string'?this.secrets.get(ref).get(header.kid):undefined;return secret?decrypt({secret},jwe):{valid:false}}
    const keys=this.refs.get(ref),header=jweHeader(jwe);if(!keys||!header)return {valid:false};
    const jwk=header.kid!==undefined?keys.get(header.kid):keys.size===1?[...keys.values()][0]:undefined;
    return jwk?decrypt({jwk},jwe):{valid:false};
  }
}
/** The crypto processor's JWE messages (contracts/messages.xml: encrypt, decrypt,
    public-key), shared by every processor implementation. */
export async function joseEffect(event,d,keyring,publicKeys={},options={}) {
  if(event==='encrypt'&&d.keyRef!==undefined){
    // Sealed to the processor itself: "dir" with its own secret (never one the chart passes).
    try{const own=keyring.currentSecret(d.keyRef);if(d.alg!=='dir'||d.secret!==undefined||d.jwk!==undefined||!own)throw Error('No sealing key');return ['encrypt.ok',{valid:true,jwe:await encrypt({alg:'dir',enc:d.enc,secret:own.secret,kid:own.kid,cty:d.cty},d.plaintext,options)}]}
    catch{return ['encrypt.ok',{valid:false}]}
  }
  if(event==='encrypt'){
    try{if(d.alg==='dir'?typeof d.secret!=='string'||!d.secret:!d.jwk)throw Error('No recipient key');return ['encrypt.ok',{valid:true,jwe:await encrypt(d,d.plaintext,options)}]}
    catch{return ['encrypt.ok',{valid:false}]}
  }
  if(event==='decrypt'){const r=await keyring.decrypt(d.keyRef,d.jwe);return ['decrypt.ok',r.valid?{valid:true,header:r.header,plaintext:r.plaintext}:{valid:false}]}
  // OIDC Core 10.1: a JWS whose MAC key is the client_secret's UTF-8 octets.
  if(event==='mac-sign')return ['mac-sign.ok',{jwt:await macSign(d.secret,{typ:d.type},d.claims)}];
  if(event==='public-key'){const jwk=publicKeys[d.keyRef];if(!jwk)throw Error('No public key '+d.keyRef);return ['public-key.ok',{jwk:{...jwk}}]}
  throw Error('Not a JWE message '+event);
}
