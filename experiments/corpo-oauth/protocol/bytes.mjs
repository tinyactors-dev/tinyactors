// Checks of bytes and key material, for the crypto processors' image-check and
// secret-strength (adapters.mjs, the deterministic adapters, the lab's). Host
// code: a chart sends what it must judge and reads the verdict.

const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';

// The first bytes of a base64 string, as numbers.
function base64Prefix(data, count) {
  let bits = 0, value = 0;
  const out = [];
  for (let i = 0; i < data.length && out.length < count; i++) {
    const c = alphabet.indexOf(data[i]);
    if (c < 0) break;
    value = value << 6 | c;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push(value >> bits & 255);
    }
  }
  return out;
}

// CIMD 03 "Displaying Logos to End-Users": a logo is shown only when its bytes
// (base64) are a valid raster image of the type it claims (PNG, JPEG, GIF or
// WebP, by their signatures), at most 64 KiB, and never SVG, which can carry
// script and so would not satisfy this issuer's content security policy.
export function imageValid({type, data} = {}) {
  if (typeof type !== 'string' || typeof data !== 'string' || !data || data.length > 87384 || !/^[A-Za-z0-9+/]+={0,2}$/.test(data)) return false;
  const b = base64Prefix(data, 12), starts = bytes => bytes.every((x, i) => b[i] === x);
  if (type === 'image/png') return starts([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  if (type === 'image/jpeg') return starts([0xff, 0xd8, 0xff]);
  if (type === 'image/gif') return starts([0x47, 0x49, 0x46, 0x38]) && (b[4] === 0x37 || b[4] === 0x39) && b[5] === 0x61;
  if (type === 'image/webp') return starts([0x52, 0x49, 0x46, 0x46]) && b[8] === 0x57 && b[9] === 0x45 && b[10] === 0x42 && b[11] === 0x50;
  return false;
}

// RFC 7518 5.1 and 5.2: the content key's octets for each content encryption
// algorithm.
const contentKeyOctets = {A128GCM: 16, A256GCM: 32, 'A128CBC-HS256': 32, 'A256CBC-HS512': 64};

// OIDC Core 16.19: "client_secret values MUST also contain at least the minimum
// of number of octets required for MAC keys for the particular algorithm used":
// 32 for HS256, and for "dir" (enc given) the content key's size too.
export function secretStrong({secret, enc} = {}) {
  if (typeof secret !== 'string') return false;
  const octets = new TextEncoder().encode(secret).length;
  return octets >= Math.max(32, typeof enc === 'string' ? contentKeyOctets[enc] || 0 : 0);
}
