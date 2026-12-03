// What a decoded JWT must look like, for the crypto processors' jwt-decode and
// verify: the chart names the kind and the values it expects (the issuer, the
// audience, the method and URI, the time), the processor checks the token's
// header and claims, and answers conforms. Host code: the charts never read a
// token's structure to decide whether it is well formed.
import {publicKey} from './jwk.mjs';

const finite = value => typeof value === 'number' && isFinite(value);
const visible = /^[\x21-\x7e]{1,255}$/;
const token = value => typeof value === 'string' && visible.test(value);
const object = value => !!value && typeof value === 'object' && !Array.isArray(value);

// RFC 9449 4.3 (item 9 and the note after the list): htu matches the URI of the
// request, ignoring query and fragment, after syntax- and scheme-based
// normalization (RFC 3986 6.2.2, 6.2.3): scheme and host compared without case,
// the scheme's default port dropped, an empty path as "/", percent-encoded
// unreserved characters decoded and other percent-encodings in upper case.
export function normalizedHTTPURI(value) {
  if (typeof value !== 'string') return null;
  const m = /^([A-Za-z][A-Za-z0-9+.-]*):\/\/([^\/?#@]*)([^?#]*)(?:\?[^#]*)?(?:#[\s\S]*)?$/.exec(value);
  if (!m) return null;
  const scheme = m[1].toLowerCase();
  if (scheme !== 'https' && scheme !== 'http') return null;
  let host = m[2].toLowerCase();
  const port = /:([0-9]*)$/.exec(host);
  if (!host) return null;
  if (port && (port[1] === '' || scheme === 'https' && port[1] === '443' || scheme === 'http' && port[1] === '80'))
    host = host.slice(0, host.length - port[0].length);
  const path = (m[3] || '/').replace(/%([0-9A-Fa-f]{2})/g, (all, hex) => {
    const c = String.fromCharCode(parseInt(hex, 16));
    return /[A-Za-z0-9\-._~]/.test(c) ? c : '%' + hex.toUpperCase();
  });
  return scheme + '://' + host + path;
}
const sameHTTPURI = (a, b) => { const n = normalizedHTTPURI(a); return n !== null && n === normalizedHTTPURI(b); };
// RFC 9449 8.1: a nonce is 1*NQCHAR (%x21 / %x23-5B / %x5D-7E).
const nonceShape = nonce => nonce === undefined || typeof nonce === 'string' && /^[\x21\x23-\x5b\x5d-\x7e]{1,255}$/.test(nonce);

const kinds = {
  // RFC 9449 4.2-4.3, and 7.1 with ath: a DPoP proof, dpop+jwt, RS256 with a
  // public RSA key in its header, the request's method and URI, a jti, an iat;
  // to a resource also ath, the access token's hash. Its signature, time window
  // and single use are the chart's steps.
  'dpop-proof'(h, c, e) {
    return h.typ === 'dpop+jwt' && h.alg === 'RS256' && publicKey(h.jwk, {ec: false}) &&
      c.htm === e.htm && sameHTTPURI(c.htu, e.htu) && nonceShape(c.nonce) && token(c.jti) && finite(c.iat) &&
      (!e.ath || typeof c.ath === 'string' && /^[A-Za-z0-9_-]{43}$/.test(c.ath));
  },
  // RFC 9068 2.2 and 4: a JWT access token of this issuer for this resource.
  'access-token'(h, c, e) {
    return typeof h.typ === 'string' && ['at+jwt', 'application/at+jwt'].includes(h.typ.toLowerCase()) &&
      c.iss === e.issuer && (c.aud === e.audience || Array.isArray(c.aud) && c.aud.length > 0 && c.aud.every(a => typeof a === 'string') && c.aud.includes(e.audience)) &&
      typeof c.sub === 'string' && c.sub.length > 0 && typeof c.client_id === 'string' && c.client_id.length > 0 &&
      typeof c.jti === 'string' && c.jti.length > 0 && finite(c.exp) && finite(c.iat) && (c.nbf === undefined || finite(c.nbf)) && typeof c.scope === 'string';
  },
  // The Client Attestation JWT (draft section 5.1): typed
  // oauth-client-attestation+jwt, an allowed algorithm, issued by a trusted
  // attester for the client (subject; any client when null), unexpired, with
  // the client instance's public key in cnf.jwk.
  'client-attestation'(h, c, e) {
    const jwk = c.cnf && c.cnf.jwk;
    return h.typ === 'oauth-client-attestation+jwt' && e.algorithms.includes(h.alg) && e.issuers.includes(c.iss) &&
      (e.subject === null ? typeof c.sub === 'string' : c.sub === e.subject) &&
      finite(c.exp) && c.exp > e.now && finite(c.iat) && c.iat <= e.now + 60 &&
      object(jwk) && (jwk.kty === 'RSA' && publicKey(jwk, {ec: false}) || jwk.kty === 'EC' && e.ecKeys === true && publicKey(jwk, {ec: true}));
  },
  // The Client Attestation PoP JWT (draft section 5.2): typed
  // oauth-client-attestation-pop+jwt, the instance key's algorithm, for this
  // issuer, recent, with a jti.
  'client-attestation-pop'(h, c, e) {
    return h.typ === 'oauth-client-attestation-pop+jwt' && h.alg === e.algorithm &&
      (c.aud === e.audience || Array.isArray(c.aud) && c.aud.length === 1 && c.aud[0] === e.audience) &&
      token(c.jti) && finite(c.iat) && Math.abs(c.iat - e.now) <= 300 && (c.exp === undefined || typeof c.exp === 'number' && c.exp > e.now) &&
      (c.challenge === undefined || token(c.challenge));
  },
};

// decoded: a jwt-decode or verify answer ({valid, header, claims, unsecured}).
export function conforms(decoded, expect) {
  if (!decoded || decoded.valid !== true || decoded.unsecured || !object(decoded.header) || !object(decoded.claims)) return false;
  const check = kinds[expect && expect.kind];
  if (!check) throw Error('Unknown JWT kind: ' + (expect && expect.kind));
  return check(decoded.header, decoded.claims, expect) === true;
}

// The answer with conforms added, when the request named what it expects.
export const withExpectation = (answer, expect) => expect === undefined ? answer : {...answer, conforms: conforms(answer, expect)};

// A processor's reply with conforms added: jwt-decode and verify requests that
// carry expect.
export const expectedReply = (event, request, reply) =>
  reply && (event === 'jwt-decode' || event === 'verify') && request && request.expect !== undefined ? [reply[0], withExpectation(reply[1], request.expect)] : reply;
