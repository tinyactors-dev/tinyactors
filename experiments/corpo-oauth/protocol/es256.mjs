// ES256 (ECDSA with P-256 and SHA-256, RFC 7518 3.4) for the processors, free of
// Node so the lab runs it on WebCrypto too (feature es256-signing).
//
// RFC 8725 3.4: "JWT libraries SHOULD implement ECDSA using the deterministic
// approach defined in [RFC6979]". Signing here derives the per-message value k
// from the private key and the message digest with HMAC_DRBG (RFC 6979 3.2), so
// no random source can leak the key; the signature is the ordinary ECDSA
// signature (R || S, 64 octets, RFC 7518 3.4) that any verifier accepts.
// Verification is the platform's own (Node's crypto or WebCrypto), after the
// format and curve checks below: a JWS signature that is not exactly 64 octets
// (a DER signature, a truncated one) or whose R or S is outside [1, n-1] is
// refused, and a key that is not a P-256 point on the curve is refused.
// The HMAC and digest are passed in: {hmac(key, data), sha256(data)}, both
// returning (promises of) Uint8Arrays.

const P=0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn;
const N=0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551n;
const A=P-3n;
const B=0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604bn;
const G=[0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296n,0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5n];

const mod=(a,m)=>{const r=a%m;return r<0n?r+m:r};
function inverse(a,m){let [t,newT,r,newR]=[0n,1n,m,mod(a,m)];while(newR!==0n){const q=r/newR;[t,newT]=[newT,t-q*newT];[r,newR]=[newR,r-q*newR]}if(r!==1n)throw Error('Not invertible');return mod(t,m)}
// Affine point arithmetic over P-256 (null is the point at infinity).
function add(p,q){
  if(p===null)return q;if(q===null)return p;
  if(p[0]===q[0]){if(mod(p[1]+q[1],P)===0n)return null;const l=mod((3n*p[0]*p[0]+A)*inverse(2n*p[1],P),P);const x=mod(l*l-2n*p[0],P);return[x,mod(l*(p[0]-x)-p[1],P)]}
  const l=mod((q[1]-p[1])*inverse(q[0]-p[0],P),P);const x=mod(l*l-p[0]-q[0],P);return[x,mod(l*(p[0]-x)-p[1],P)];
}
function multiply(k,point){let result=null,addend=point;while(k>0n){if(k&1n)result=add(result,addend);addend=add(addend,addend);k>>=1n}return result}

export const bytesToInteger=bytes=>{let n=0n;for(const b of bytes)n=(n<<8n)|BigInt(b);return n};
export function integerToBytes(n,length=32){const out=new Uint8Array(length);for(let i=length-1;i>=0;i--){out[i]=Number(n&0xffn);n>>=8n}if(n!==0n)throw Error('Integer too large');return out}
const concat=(...parts)=>{const out=new Uint8Array(parts.reduce((n,p)=>n+p.length,0));let at=0;for(const p of parts){out.set(p,at);at+=p.length}return out};
function base64urlBytes(value){
  if(typeof value!=='string'||!/^[A-Za-z0-9_-]+$/.test(value))throw Error('Invalid base64url');
  const text=atob(value.replaceAll('-','+').replaceAll('_','/')+'==='.slice((value.length+3)%4));return Uint8Array.from(text,c=>c.charCodeAt(0));
}

/** Whether jwk is a public P-256 key whose point lies on the curve (SP 800-56A
    5.6.2.3.4, partial public-key validation): x and y of 32 octets, in [0, p-1],
    not the point at infinity, y^2 = x^3 - 3x + b. */
export function p256Point(jwk){
  try{
    if(!jwk||jwk.kty!=='EC'||jwk.crv!=='P-256'||jwk.d!==undefined)return false;
    const xb=base64urlBytes(jwk.x),yb=base64urlBytes(jwk.y);if(xb.length!==32||yb.length!==32)return false;
    const x=bytesToInteger(xb),y=bytesToInteger(yb);if(x>=P||y>=P)return false;
    return mod(y*y,P)===mod(x*x*x+A*x+B,P);
  }catch{return false}
}
/** RFC 7518 3.4: an ES256 JWS signature is R || S, 32 octets each; R and S in [1, n-1]. */
export function es256SignatureShape(signature){
  if(!(signature instanceof Uint8Array)||signature.length!==64)return false;
  const r=bytesToInteger(signature.subarray(0,32)),s=bytesToInteger(signature.subarray(32));
  return r>0n&&r<N&&s>0n&&s<N;
}

/** RFC 6979 3.2 with HMAC-SHA256 for P-256 (qlen = hlen = 256): the
    deterministic per-message value k for private scalar x and digest h1. */
export async function rfc6979Nonce(x,h1,{hmac}){
  const xOctets=integerToBytes(x),hOctets=integerToBytes(mod(bytesToInteger(h1),N));
  let V=new Uint8Array(32).fill(1),K=new Uint8Array(32);
  K=await hmac(K,concat(V,[0],xOctets,hOctets));V=await hmac(K,V);
  K=await hmac(K,concat(V,[1],xOctets,hOctets));V=await hmac(K,V);
  for(;;){
    V=await hmac(K,V);const k=bytesToInteger(V);
    if(k>=1n&&k<N)return k;
    K=await hmac(K,concat(V,[0]));V=await hmac(K,V);
  }
}
/** The ES256 signature (R || S) of message by private scalar d (a bigint, or the
    JWK's base64url "d"), with k from RFC 6979: the same message and key always
    give the same signature, and k never comes from a random source. */
export async function signES256(d,message,{hmac,sha256}){
  const x=typeof d==='bigint'?d:bytesToInteger(base64urlBytes(d));if(x<=0n||x>=N)throw Error('Invalid P-256 private key');
  const h1=await sha256(message),e=mod(bytesToInteger(h1),N);
  for(let extra=0;;extra++){
    // A k that gives r = 0 or s = 0 (probability ~2^-256) is never used; the
    // next attempt derives another k, still from the key and the message only.
    const k=await rfc6979Nonce(x,extra?concat(h1,[extra]):h1,{hmac});
    const point=multiply(k,G),r=mod(point[0],N);if(r===0n)continue;
    const s=mod(inverse(k,N)*(e+x*r),N);if(s===0n)continue;
    return concat(integerToBytes(r),integerToBytes(s));
  }
}
export const curveOrder=N;
