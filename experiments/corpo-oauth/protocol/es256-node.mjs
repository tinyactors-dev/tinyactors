// ES256 on Node's crypto for the deterministic and production processors
// (feature es256-signing): RFC 6979 deterministic signing (protocol/es256.mjs),
// and verification by Node's own ECDSA verifier after the format and curve
// checks of RFC 7518 3.4.
import {createHash,createHmac,createPublicKey,verify} from 'node:crypto';
import {signES256,es256SignatureShape,p256Point} from './es256.mjs';

const io={hmac:async(key,data)=>new Uint8Array(createHmac('sha256',key).update(data).digest()),sha256:async data=>new Uint8Array(createHash('sha256').update(data).digest())};
const b64=value=>Buffer.from(value).toString('base64url');

/** A P-256 key object, or an exception: never another curve or key type. */
export function p256Key(key){if(key?.asymmetricKeyType!=='ec'||key.asymmetricKeyDetails?.namedCurve!=='prime256v1')throw Error('Invalid P-256 key');return key}
/** A compact JWS signed ES256 with a P-256 private KeyObject, k from RFC 6979. */
export async function es256JWT(privateKey,header,claims){
  const d=p256Key(privateKey).export({format:'jwk'}).d;
  const message=b64(JSON.stringify({...header,alg:'ES256'}))+'.'+b64(JSON.stringify(claims));
  return message+'.'+b64(await signES256(d,Buffer.from(message),io));
}
/** Whether signature (R || S) over the JWS signing input is valid for a P-256
    public key: 64 octets, R and S in [1, n-1], then Node's verifier. */
export function es256Valid(publicKey,signingInput,signature){
  try{
    if(!es256SignatureShape(new Uint8Array(signature)))return false;
    return verify('sha256',Buffer.from(signingInput),{key:p256Key(publicKey),dsaEncoding:'ieee-p1363'},signature);
  }catch{return false}
}
/** The same for a public JWK, which must be a P-256 point on the curve. */
export function es256ValidJWK(jwk,signingInput,signature){
  if(!p256Point(jwk))return false;
  try{return es256Valid(createPublicKey({key:{kty:'EC',crv:'P-256',x:jwk.x,y:jwk.y},format:'jwk'}),signingInput,signature)}catch{return false}
}
