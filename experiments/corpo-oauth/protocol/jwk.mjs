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
