// JOSE for the lab's crypto processor, on WebCrypto, so it runs in a browser and
// in Node alike: SHA-256 digests, RS256 (RSASSA-PKCS1-v1_5) signing and
// verification, JWT parsing with the same strictness as the server's processors.
// Keys come from the unsafe test fixtures: the lab is a simulation, never a service.
import {strictJSON} from '../protocol/transport-core.mjs';

const subtle=globalThis.crypto.subtle;
const encoder=new TextEncoder();

export function base64url(bytes) {
  let text='';for(const byte of new Uint8Array(bytes))text+=String.fromCharCode(byte);
  return btoa(text).replaceAll('+','-').replaceAll('/','_').replace(/=+$/,'');
}
export function fromBase64url(value) {
  if(typeof value!=='string'||!/^[A-Za-z0-9_-]*$/.test(value))throw Error('Invalid JOSE encoding');
  const padded=value.replaceAll('-','+').replaceAll('_','/')+'==='.slice((value.length+3)%4);
  const bytes=Uint8Array.from(atob(padded),c=>c.charCodeAt(0));
  if(base64url(bytes)!==value)throw Error('Noncanonical JOSE encoding');
  return bytes;
}
export async function sha256(value) {
  return new Uint8Array(await subtle.digest('SHA-256',typeof value==='string'?encoder.encode(value):value));
}
/** base64url(SHA-256(value)): the processors' `hash`. */
export async function hash(value){return base64url(await sha256(value))}
/** OIDC Core 3.1.3.6: the left half of the SHA-256 digest (at_hash, c_hash). */
export async function oidcHash(value){return base64url((await sha256(value)).subarray(0,16))}

const algorithm={name:'RSASSA-PKCS1-v1_5',hash:'SHA-256'};
function pemBody(pem){return Uint8Array.from(atob(pem.replace(/-----[^-]+-----/g,'').replace(/\s+/g,'')),c=>c.charCodeAt(0))}
/** {privateKey, publicKey, jwk} from a PKCS#8 PEM. */
export async function importKeyPair(pem) {
  const privateKey=await subtle.importKey('pkcs8',pemBody(pem),algorithm,true,['sign']);
  const full=await subtle.exportKey('jwk',privateKey);
  const jwk={kty:'RSA',n:full.n,e:full.e};
  const publicKey=await subtle.importKey('jwk',jwk,algorithm,true,['verify']);
  return {privateKey,publicKey,jwk};
}
export async function importPublicJWK(jwk) {
  if(!jwk||jwk.kty!=='RSA'||typeof jwk.n!=='string'||typeof jwk.e!=='string'||fromBase64url(jwk.n).length<256)throw Error('Invalid RSA key');
  return subtle.importKey('jwk',{kty:'RSA',n:jwk.n,e:jwk.e},algorithm,true,['verify']);
}
export async function signJWT(privateKey,header,claims) {
  const message=base64url(encoder.encode(JSON.stringify(header)))+'.'+base64url(encoder.encode(JSON.stringify(claims)));
  return message+'.'+base64url(await subtle.sign(algorithm,privateKey,encoder.encode(message)));
}
/** The parts of a compact JWS, or an exception: the strictness of the server's processors. */
export function parts(jwt,{unsecured=false}={}) {
  if(typeof jwt!=='string')throw Error('Invalid JWT');const chunks=jwt.split('.');if(chunks.length!==3)throw Error('Invalid JWT');
  const decode=s=>strictJSON(new TextDecoder('utf8',{fatal:true}).decode(fromBase64url(s)));
  const header=decode(chunks[0]),claims=decode(chunks[1]);
  if(!header||typeof header!=='object'||Array.isArray(header)||!claims||typeof claims!=='object'||Array.isArray(claims))throw Error('Invalid JWT objects');
  if(typeof header.alg!=='string'||header.crit!==undefined||header.b64===false||header.kid!==undefined&&typeof header.kid!=='string'||header.typ!==undefined&&typeof header.typ!=='string'||header.cty!==undefined&&typeof header.cty!=='string')throw Error('Unsupported JOSE header');
  const signature=unsecured&&header.alg==='none'&&chunks[2]===''?new Uint8Array(0):fromBase64url(chunks[2]);
  return {chunks,header,claims,signature};
}
export async function verifySignature(publicKey,chunks,signature) {
  return subtle.verify(algorithm,publicKey,signature,encoder.encode(chunks[0]+'.'+chunks[1]));
}

// ES256 for the lab's processors (final-transport stream, es256-signing): RFC 6979
// deterministic signing (protocol/es256.mjs) with WebCrypto's HMAC, and
// WebCrypto's ECDSA verifier after the format and curve checks of RFC 7518 3.4.
import {signES256,es256SignatureShape,p256Point} from '../protocol/es256.mjs';
const ecdsa={name:'ECDSA',namedCurve:'P-256'};
const es256IO={
  hmac:async(key,data)=>new Uint8Array(await subtle.sign('HMAC',await subtle.importKey('raw',key,{name:'HMAC',hash:'SHA-256'},false,['sign']),data)),
  sha256:async data=>sha256(data)};
/** {d, jwk: the public P-256 JWK, publicKey} from a PKCS#8 PEM of a P-256 key. */
export async function importES256(pem) {
  const privateKey=await subtle.importKey('pkcs8',pemBody(pem),ecdsa,true,['sign']);
  const full=await subtle.exportKey('jwk',privateKey),jwk={kty:'EC',crv:'P-256',x:full.x,y:full.y};
  return {d:full.d,jwk,publicKey:await subtle.importKey('jwk',jwk,ecdsa,true,['verify'])};
}
export async function signES256JWT(key,header,claims) {
  const message=base64url(encoder.encode(JSON.stringify({...header,alg:'ES256'})))+'.'+base64url(encoder.encode(JSON.stringify(claims)));
  return message+'.'+base64url(await signES256(key.d,encoder.encode(message),es256IO));
}
/** Whether an ES256 signature (R || S) over the JWS's signing input is valid for a public P-256 JWK. */
export async function verifyES256(jwk,chunks,signature) {
  if(!p256Point(jwk)||!es256SignatureShape(signature))return false;
  const key=await subtle.importKey('jwk',{kty:'EC',crv:'P-256',x:jwk.x,y:jwk.y},ecdsa,false,['verify']);
  return subtle.verify({name:'ECDSA',hash:'SHA-256'},key,signature,encoder.encode(chunks[0]+'.'+chunks[1]));
}
