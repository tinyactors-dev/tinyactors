// URIs, for the HTTP processors' http.uris (adapters.mjs, the deterministic
// adapters, the lab's). Host code: a chart sends the URIs it must judge and reads
// what they are made of; it never parses a URI itself.

// RFC 4291 2.2: an IPv6 address in text form (no zone identifier).
function ipv6(value) {
  if (!value || value.includes('%')) return false;
  if (value.includes('.')) {
    const last = value.lastIndexOf(':');
    if (last < 0) return false;
    const octets = value.slice(last + 1).split('.');
    if (octets.length !== 4 || octets.some(o => !/^(0|[1-9][0-9]{0,2})$/.test(o) || Number(o) > 255)) return false;
    value = value.slice(0, last) + ':0:0';
  }
  const split = value.split('::');
  if (split.length > 2) return false;
  const a = split[0] ? split[0].split(':') : [], b = split.length === 2 && split[1] ? split[1].split(':') : [];
  if (a.concat(b).some(p => !/^[0-9A-Fa-f]{1,4}$/.test(p))) return false;
  return split.length === 2 ? a.length + b.length < 8 : a.length === 8;
}

// RFC 3986 3.2.2 and 3.2.3, for http and https: a DNS name or an IP literal, an
// optional port up to 65535, no user information.
function authorityValid(authority) {
  const m = /^(\[[^\]]+\]|[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?)(?::([0-9]{1,5}))?$/.exec(authority);
  if (!m || m[2] !== undefined && Number(m[2]) > 65535 || /\.\./.test(m[1])) return false;
  return m[1][0] !== '[' || ipv6(m[1].slice(1, -1));
}

// The names of a query's parameters, decoded (application/x-www-form-urlencoded);
// null when one does not decode.
function queryNames(query) {
  try {
    return query.split('&').map(p => decodeURIComponent(p.split('=')[0].replace(/\+/g, ' ')));
  } catch {
    return null;
  }
}

const loopbackHosts = ['localhost', '127.0.0.1', '[::1]'];

// RFC 3986: an absolute URI made of its components, or null. The scheme and the
// host are lower-cased; everything else is as written. origin is the RFC 6454
// serialization of an https URL, as a browser gives it to postMessage (scheme,
// host, a port other than 443), else null.
export function parseURI(value) {
  if (typeof value !== 'string' || /[^A-Za-z0-9\-._~:/?#\[\]@!$&'()*+,;=%]/.test(value) || /%(?![0-9a-fA-F]{2})/.test(value)) return null;
  const m = /^([A-Za-z][A-Za-z0-9+.-]*):(?:\/\/([^/?#]*))?([^?#]*)(?:\?([^#]*))?(?:#(.*))?$/.exec(value);
  if (!m || m[2] && m[2].includes('@') || /[\[\]]/.test(m[3]) || m[4] !== undefined && /[\[\]]/.test(m[4])) return null;
  const scheme = m[1].toLowerCase(), authority = m[2] || '', host = authority.replace(/:[0-9]+$/, '').toLowerCase();
  if ((scheme === 'http' || scheme === 'https') && !authorityValid(authority)) return null;
  const port = /:([0-9]+)$/.exec(authority);
  return {
    scheme, authority, host,
    port: port ? port[1] : null,
    path: m[3],
    query: m[4] ?? null,
    fragment: m[5] ?? null,
    queryNames: m[4] === undefined ? [] : queryNames(m[4]),
    origin: scheme === 'https' && authority ? 'https://' + host + (port && port[1] !== '443' ? ':' + port[1] : '') : null,
    loopback: scheme === 'http' && loopbackHosts.includes(host),
    // The URI as written with its port taken out of the authority: two native
    // loopback redirect URIs that differ only in the port compare equal.
    withoutPort: authority ? value.slice(0, value.indexOf('://') + 3) + authority.replace(/:[0-9]+$/, '') + value.slice(value.indexOf('://') + 3 + authority.length) : value,
  };
}

function parseValue(value) {
  if (Array.isArray(value)) return value.map(parseURI);
  if (value && typeof value === 'object') return Object.fromEntries(Object.entries(value).map(([name, member]) => [name, parseURI(member)]));
  return parseURI(value);
}

// The answer to urn:corpo:http http.uris: each value parsed; a list element by
// element, a map member by member.
export function parseURIs(uris) {
  const out = {};
  for (const [name, value] of Object.entries(uris && typeof uris === 'object' ? uris : {})) out[name] = parseValue(value);
  return {uris: out};
}
