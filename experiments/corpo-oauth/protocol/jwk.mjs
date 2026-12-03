// Public JSON Web Keys, for the crypto processors (adapters.mjs, the
// deterministic adapters, the lab's). Host code: the charts send a key to
// urn:corpo:crypto and read the processor's answer, and never parse a key.

// RFC 7638 3.2: the thumbprint's input is the key's required members, in
// lexicographic order, with no whitespace. null when the key is not an RSA or
// EC public key with those members.
export function thumbprintInput(jwk) {
  if (!jwk || typeof jwk !== 'object' || Array.isArray(jwk)) return null;
  if (jwk.kty === 'RSA' && typeof jwk.n === 'string' && typeof jwk.e === 'string')
    return JSON.stringify({e: jwk.e, kty: 'RSA', n: jwk.n});
  if (jwk.kty === 'EC' && typeof jwk.crv === 'string' && typeof jwk.x === 'string' && typeof jwk.y === 'string')
    return JSON.stringify({crv: jwk.crv, kty: 'EC', x: jwk.x, y: jwk.y});
  return null;
}

// OIDC Core 7.4: sub_jwk is a bare public key, never an X.509 certificate chain
// and never a private key.
const privateOrChain = ['d', 'p', 'q', 'dp', 'dq', 'qi', 'k', 'x5c', 'x5u', 'x5t'];
export function bareJWK(jwk) {
  return thumbprintInput(jwk) !== null && privateOrChain.every(name => jwk[name] === undefined);
}

// The answer to urn:corpo:crypto jwk-thumbprint: the RFC 7638 SHA-256
// thumbprint, base64url, by the processor's own hash.
export async function jwkThumbprint(jwk, hash) {
  const input = thumbprintInput(jwk);
  if (input === null) return {valid: false, thumbprint: '', bare: false};
  return {valid: true, thumbprint: await hash(input), bare: bareJWK(jwk)};
}

// SP 800-56A rev. 3, 5.6.2.3.4 (ECC Partial Public-Key Validation) for P-256:
// not the point at infinity, coordinates in [0, p-1], and on the curve.
function p256Coordinate(value) {
  if (typeof value !== 'string' || !/^[A-Za-z0-9_-]{43}$/.test(value)) return null;
  const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  let n = 0n;
  for (const c of value) n = n * 64n + BigInt(alphabet.indexOf(c));
  if (n % 4n !== 0n) return null;
  return n / 4n;
}
export function p256PublicPoint(jwk) {
  if (!jwk || jwk.kty !== 'EC' || jwk.crv !== 'P-256') return false;
  const x = p256Coordinate(jwk.x), y = p256Coordinate(jwk.y);
  if (x === null || y === null) return false;
  const p = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn;
  const b = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604bn;
  if (x >= p || y >= p || x === 0n && y === 0n) return false;
  return (y * y) % p === ((x * x % p) * x + (p - 3n) * x + b) % p;
}

// RFC 7518 6.3.1: n and e are base64urlUInt, no leading zero octet.
function integerEncoding(value) {
  if (typeof value !== 'string' || !/^[A-Za-z0-9_-]+$/.test(value) || value.length % 4 === 1 || value.length < 2) return false;
  const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_', last = alphabet.indexOf(value[value.length - 1]);
  return (alphabet.indexOf(value[0]) << 2 | alphabet.indexOf(value[1]) >> 4) !== 0 && (value.length % 4 !== 2 || (last & 15) === 0) && (value.length % 4 !== 3 || (last & 3) === 0);
}
const signatureOps = ['sign', 'verify'], encryptionOps = ['encrypt', 'decrypt', 'wrapKey', 'unwrapKey', 'deriveKey', 'deriveBits'];

// A JWK Set of public keys (RFC 7517 4 and 5, RFC 7518 6): RSA keys always; P-256
// keys when ec is set (OIDC Core 10.2, for encryption; also for ES256
// signatures when ecSignatures is set, RFC 7518 3.4); no private member;
// distinct key ids; use and key_ops that agree.
export function publicKeySet(jwks, {ec = false, ecSignatures = false} = {}) {
  if (!jwks || typeof jwks !== 'object' || Array.isArray(jwks) || !Array.isArray(jwks.keys)) return false;
  const keyIds = [];
  const kid = k => {
    if (k.kid === undefined) return true;
    if (typeof k.kid !== 'string' || !k.kid || keyIds.includes(k.kid)) return false;
    keyIds.push(k.kid);
    return true;
  };
  return jwks.keys.every(k => {
    if (!k || typeof k !== 'object' || Array.isArray(k)) return false;
    if (ec && k.kty === 'EC')
      return p256PublicPoint(k) && k.d === undefined && k.k === undefined &&
        (k.use === undefined || k.use === 'enc' || k.use === 'sig' && ecSignatures) && kid(k);
    if (k.kty !== 'RSA' || !integerEncoding(k.n) || !integerEncoding(k.e) || ['d', 'p', 'q', 'dp', 'dq', 'qi', 'oth', 'k'].some(name => k[name] !== undefined)) return false;
    if (!kid(k)) return false;
    if (k.use !== undefined && !['sig', 'enc'].includes(k.use) || k.alg !== undefined && typeof k.alg !== 'string') return false;
    if (k.key_ops !== undefined && (!Array.isArray(k.key_ops) || k.key_ops.some((op, i) => typeof op !== 'string' || !op || k.key_ops.indexOf(op) !== i) ||
      k.use === 'sig' && k.key_ops.some(op => !signatureOps.includes(op)) || k.use === 'enc' && k.key_ops.some(op => !encryptionOps.includes(op)))) return false;
    return true;
  });
}

// One public key: an RSA key as publicKeySet takes it, or, when ec is set, a P-256 point.
export function publicKey(jwk, {ec = false} = {}) {
  if (!jwk || typeof jwk !== 'object' || Array.isArray(jwk)) return false;
  if (jwk.kty === 'EC') return ec && p256PublicPoint(jwk);
  return publicKeySet({keys: [jwk]});
}

const privateRSA = ['d', 'p', 'q', 'dp', 'dq', 'qi', 'oth', 'k'];
const forKid = header => k => header.kid === undefined || k.kid === header.kid;
// A key for signatures: no use, or "sig"; no alg, or this one.
const forSignatures = alg => k => (k.alg === undefined || k.alg === alg) && (k.use === undefined || k.use === 'sig');
const verifies = k => k.key_ops === undefined || Array.isArray(k.key_ops) && k.key_ops.includes('verify') &&
  k.key_ops.every((op, i, all) => typeof op === 'string' && all.indexOf(op) === i);

// The key that verifies a JWS with this header (RFC 7515 4.1.4: its kid, when it
// names one): with an ES256 header and ES256 allowed, the one public P-256 point
// for ES256 signatures (RFC 7518 3.4); otherwise the one public RSA key for RS256
// (RFC 7523 3, OIDC Core 6.2). null unless exactly one key qualifies.
function signatureKey(keys, header, algorithms) {
  if (!header || typeof header !== 'object') return null;
  const ok = k => !!k && typeof k === 'object';
  if (header.alg === 'ES256') {
    if (!algorithms.includes('ES256')) return null;
    const found = keys.filter(k => ok(k) && p256PublicPoint(k) && k.d === undefined && forSignatures('ES256')(k) && forKid(header)(k));
    return found.length === 1 ? found[0] : null;
  }
  const found = keys.filter(k => ok(k) && k.kty === 'RSA' && typeof k.n === 'string' && typeof k.e === 'string' &&
    privateRSA.every(name => k[name] === undefined) && forSignatures('RS256')(k) && verifies(k) && forKid(header)(k));
  return found.length === 1 ? found[0] : null;
}

// OIDC Core 10.2: the recipient's key to encrypt to, from its JWK Set: a key for
// encryption ("use":"enc" or none) of the algorithm's type. With several, the
// one chosen must have a kid, which goes in the JOSE Header.
function encryptionKey(keys, alg) {
  const usable = keys.filter(k => {
    if (!k || typeof k !== 'object' || k.use !== undefined && k.use !== 'enc' || k.alg !== undefined && k.alg !== alg) return false;
    if (Array.isArray(k.key_ops) && !k.key_ops.includes(alg === 'ECDH-ES' ? 'deriveKey' : 'wrapKey') && !k.key_ops.includes('encrypt') && !k.key_ops.includes('deriveBits')) return false;
    return alg === 'RSA-OAEP-256' ? k.kty === 'RSA' && typeof k.n === 'string' && typeof k.e === 'string' :
      alg === 'ECDH-ES' ? k.kty === 'EC' && k.crv === 'P-256' && typeof k.x === 'string' && typeof k.y === 'string' : false;
  });
  if (!usable.length || usable.length > 1 && typeof usable[0].kid !== 'string') return null;
  const k = usable[0];
  return {kid: k.kid, jwk: k.kty === 'EC' ? {kty: 'EC', crv: k.crv, x: k.x, y: k.y} : {kty: 'RSA', n: k.n, e: k.e}};
}

// The answer to urn:corpo:crypto select-key: {found, jwk, kid}.
export function selectKey({keys, use, header, algorithms, alg}) {
  if (!Array.isArray(keys)) return {found: false};
  if (use === 'enc') {
    const key = encryptionKey(keys, alg);
    return key ? {found: true, jwk: key.jwk, ...(typeof key.kid === 'string' ? {kid: key.kid} : {})} : {found: false};
  }
  const key = signatureKey(keys, header, Array.isArray(algorithms) ? algorithms : ['RS256']);
  return key ? {found: true, jwk: key, ...(typeof key.kid === 'string' ? {kid: key.kid} : {})} : {found: false};
}
