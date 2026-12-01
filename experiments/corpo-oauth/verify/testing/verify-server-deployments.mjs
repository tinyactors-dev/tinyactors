// Deployments for verify-server-test.mjs: a test CA, a TLS frontend in front
// of a backend (the way server.mjs is deployed: a TLS terminator before its
// loopback listener), and mutants, each a small change at that frontend.
// None of this is the verifier: it is what the verifier is pointed at.
import {execFileSync} from 'node:child_process';
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import {tmpdir} from 'node:os';
import {createHash} from 'node:crypto';
import {join} from 'node:path';

// A CA and certificates it issues, made with openssl in a temporary directory.
export function makeCA() {
  const directory = mkdtempSync(join(tmpdir(), 'verify-server-ca-'));
  const run = args => execFileSync('openssl', args, {cwd: directory, stdio: 'pipe'});
  run(['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem', '-days', '2', '-subj', '/CN=Verifier Test CA']);
  let serial = 1;
  return {
    directory,
    ca: readFileSync(join(directory, 'ca.pem'), 'utf8'),
    // A leaf for the names, signed by this CA (or self-signed with selfSigned).
    issue(names, {selfSigned = false} = {}) {
      const id = 'leaf' + serial++;
      const san = 'subjectAltName=' + names.map(name => /^[\d.]+$/.test(name) ? 'IP:' + name : 'DNS:' + name).join(',');
      writeFileSync(join(directory, id + '.ext'), san + '\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n');
      if (selfSigned) {
        run(['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', id + '.key', '-out', id + '.pem', '-days', '1', '-subj', '/CN=' + names[0], '-addext', san]);
      } else {
        run(['req', '-newkey', 'rsa:2048', '-nodes', '-keyout', id + '.key', '-out', id + '.csr', '-subj', '/CN=' + names[0]]);
        run(['x509', '-req', '-in', id + '.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-set_serial', String(serial + 100), '-days', '1', '-out', id + '.pem', '-extfile', id + '.ext']);
      }
      return {key: readFileSync(join(directory, id + '.key'), 'utf8'), cert: readFileSync(join(directory, id + '.pem'), 'utf8')};
    },
    close() { rmSync(directory, {recursive: true, force: true}); },
  };
}

function readBody(stream) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    stream.on('data', chunk => chunks.push(chunk));
    stream.on('end', () => resolve(Buffer.concat(chunks)));
    stream.on('error', reject);
  });
}

// A TLS frontend: terminates TLS (tls: minVersion, ciphers) with the
// certificate, forwards each request to the backend with its Host header, and
// returns the backend's response. mutate (optional) is
//   { request(exchange) -> exchange?, response(exchange, reply) -> reply? }
// over buffered requests {method, path, headers, body} and replies
// {status, headers, body}: a mutant is a few lines there.
export async function startFrontend({backend, certificate, tls = {}, mutate = {}}) {
  const target = new URL(backend);
  const server = https.createServer({...certificate, minVersion: 'TLSv1.2', ...tls}, async (incoming, outgoing) => {
    try {
      let exchange = {method: incoming.method, path: incoming.url, headers: {...incoming.headers}, body: await readBody(incoming)};
      if (mutate.request) exchange = (await mutate.request(exchange)) || exchange;
      if (exchange.reply) { send(outgoing, exchange.reply); return; }
      const headers = {...exchange.headers, 'content-length': String(exchange.body.length)};
      delete headers['transfer-encoding'];
      const reply = await new Promise((resolve, reject) => {
        const request = http.request({host: target.hostname, port: target.port, method: exchange.method, path: exchange.path, headers}, async response => {
          const replyHeaders = {...response.headers};
          delete replyHeaders['transfer-encoding']; delete replyHeaders['content-length']; delete replyHeaders.connection; delete replyHeaders['keep-alive'];
          resolve({status: response.statusCode, headers: replyHeaders, body: await readBody(response)});
        });
        request.on('error', reject);
        request.end(exchange.body);
      });
      send(outgoing, (mutate.response && (await mutate.response(exchange, reply))) || reply);
    } catch (error) {
      outgoing.writeHead(502, {'content-type': 'text/plain'}).end('frontend: ' + error.message);
    }
  });
  server.on('tlsClientError', () => {});
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  return {
    port: server.address().port,
    close: () => new Promise(resolve => { server.closeAllConnections(); server.close(() => resolve()); }),
  };
}

function send(outgoing, reply) {
  const body = Buffer.isBuffer(reply.body) ? reply.body : Buffer.from(reply.body ?? '');
  outgoing.writeHead(reply.status, {...reply.headers, 'content-length': String(body.length)});
  outgoing.end(body);
}

export function jsonBody(buffer) {
  try { return JSON.parse(Buffer.from(buffer).toString('utf8')); } catch { return undefined; }
}
export function formBody(buffer) {
  return new URLSearchParams(Buffer.from(buffer).toString('utf8'));
}

// An independent authorization server and OpenID provider: oidc-provider
// (npm), installed beside the project in build/verify-server/independent
// (it is not a dependency of the project). Returns null when it cannot be
// installed (offline, say).
export async function installOIDCProvider(root) {
  const directory = join(root, 'build/verify-server/independent');
  const entry = join(directory, 'node_modules/oidc-provider/lib/index.js');
  try { readFileSync(entry); return entry; } catch { /* not installed yet */ }
  try {
    execFileSync('mkdir', ['-p', directory]);
    writeFileSync(join(directory, 'package.json'), '{"private":true,"type":"module"}\n');
    execFileSync('npm', ['install', '--prefix', directory, '--no-audit', '--no-fund', '--no-save', 'oidc-provider@9'], {stdio: 'pipe', timeout: 120000});
    readFileSync(entry);
    return entry;
  } catch { return null; }
}

export async function startOIDCProvider({entry, issuer, certificate, tls = {}}) {
  const {default: Provider} = await import(entry);
  const {generateKeyPairSync} = await import('node:crypto');
  const {privateKey} = generateKeyPairSync('rsa', {modulusLength: 2048});
  const jwk = {...privateKey.export({format: 'jwk'}), kid: 'independent-1', alg: 'RS256', use: 'sig'};
  const provider = new Provider(issuer, {
    jwks: {keys: [jwk]},
    cookies: {keys: ['verifier-independent-cookie-key-0123456789']},
    features: {
      devInteractions: {enabled: true},
      registration: {enabled: true},
      revocation: {enabled: true},
      introspection: {enabled: true},
    },
    scopes: ['openid', 'offline_access'],
    claims: {openid: ['sub']},
    pkce: {required: () => true},
    clientDefaults: {grant_types: ['authorization_code', 'refresh_token'], response_types: ['code'], token_endpoint_auth_method: 'client_secret_basic'},
  });
  provider.on('server_error', () => {});
  const server = https.createServer({...certificate, minVersion: 'TLSv1.2', ...tls}, provider.callback());
  server.on('tlsClientError', () => {});
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  return {
    port: server.address().port,
    close: () => new Promise(resolve => { server.closeAllConnections(); server.close(() => resolve()); }),
  };
}

// Mutants of a deployment: each a small change at the TLS frontend in front
// of the real server, and the claims it breaks. A run against a mutant must
// fail exactly those; what it keeps the verifier from seeing (behind a
// certificate the client cannot trust, every exchange) is not-observable.
export function mutants() {
  const tokenCache = new Map(), refreshCache = new Map(), registered = new Map();
  let pendingRedirect = null;
  const injectedVerifier = 'verifier-mutant-injected-verifier-0123456789abcdefghijk';
  const injectedChallenge = createHashSync(injectedVerifier);
  const strip = (header) => (exchange, reply) => { const headers = {...reply.headers}; delete headers[header]; return {...reply, headers}; };
  return [
    {name: 'tls10', description: 'a TLS terminator that also negotiates TLS 1.0 and 1.1',
      tls: {minVersion: 'TLSv1', ciphers: 'DEFAULT@SECLEVEL=0'},
      expected: ['rfc9728-b0114', 'oidc-core-b0825']},
    {name: 'null-cipher', description: 'a TLS terminator that accepts a cipher suite without encryption',
      tls: {ciphers: 'ALL:eNULL@SECLEVEL=0'},
      expected: ['rfc8414-b0137', 'oidc-core-b0826', 'rfc6750-b0151', 'oidc-registration-b0145', 'oidc-discovery-b0135']},
    {name: 'self-signed', description: 'a certificate no trust anchor of the client issued', certificate: 'self-signed',
      expected: ['oauth21-17-b0079', 'oauth21-17-b0080', 'oauth21-13-b0078', 'oidc-core-b0827', 'oidc-discovery-b0136', 'oidc-registration-b0146', 'oauth21-17-b0062', 'oauth21-13-b0061', 'oauth21-17-b0074', 'oauth21-17-b0330', 'oauth21-13-b0077', 'oauth21-13-b0072', 'oauth21-13-b0316']},
    {name: 'token-cacheable', description: 'a token endpoint whose responses lack Cache-Control: no-store',
      mutate: {response: (exchange, reply) => exchange.path.startsWith('/token') ? strip('cache-control')(exchange, reply) : reply},
      expected: ['oauth21-17-b0215', 'oauth21-13-b0202']},
    {name: 'code-reuse', description: 'a token endpoint that answers a reused authorization code with the tokens it issued for it',
      mutate: {
        request(exchange) {
          if (!exchange.path.startsWith('/token')) return;
          const form = formBody(exchange.body);
          if (form.get('grant_type') === 'authorization_code' && tokenCache.has(form.get('code'))) return {...exchange, reply: tokenCache.get(form.get('code'))};
        },
        response(exchange, reply) {
          if (!exchange.path.startsWith('/token')) return;
          const form = formBody(exchange.body);
          if (form.get('grant_type') === 'authorization_code' && reply.status === 200) tokenCache.set(form.get('code'), reply);
        },
      },
      expected: ['oauth21-17-b0309', 'oauth21-13-b0295', 'oauth21-17-b0310', 'oauth21-13-b0296', 'rfc9700-b0211', 'rfc9700-b0212']},
    {name: 'refresh-reuse', description: 'a token endpoint that answers a reused (rotated-out) refresh token with its earlier response',
      mutate: {
        request(exchange) {
          if (!exchange.path.startsWith('/token')) return;
          const form = formBody(exchange.body);
          if (form.get('grant_type') === 'refresh_token' && refreshCache.has(form.get('refresh_token'))) return {...exchange, reply: refreshCache.get(form.get('refresh_token'))};
        },
        response(exchange, reply) {
          if (!exchange.path.startsWith('/token')) return;
          const form = formBody(exchange.body);
          if (form.get('grant_type') === 'refresh_token' && reply.status === 200) refreshCache.set(form.get('refresh_token'), reply);
        },
      },
      expected: ['oauth21-17-b0346', 'rfc9700-b0396', 'oauth21-17-b0344', 'oauth21-13-b0329', 'rfc9700-b0394', 'rfc9700-b0398']},
    {name: 'redirect-prefix', description: 'an authorization endpoint that matches redirect URIs by prefix',
      mutate: {
        request(exchange) {
          const url = new URL(exchange.path, 'https://frontend');
          if (url.pathname !== '/authorize') return;
          const asked = url.searchParams.get('redirect_uri');
          const known = registered.get(url.searchParams.get('client_id')) || [];
          const prefix = known.find(uri => asked && asked !== uri && asked.startsWith(uri));
          if (!prefix) return;
          pendingRedirect = {registered: prefix, asked};
          url.searchParams.set('redirect_uri', prefix);
          return {...exchange, path: url.pathname + url.search};
        },
        response(exchange, reply) {
          if (exchange.path.startsWith('/register') && reply.status === 201) {
            const body = jsonBody(reply.body);
            if (body?.client_id) registered.set(body.client_id, body.redirect_uris || []);
          }
          const location = reply.headers.location;
          if (pendingRedirect && typeof location === 'string' && location.startsWith(pendingRedirect.registered + '?')) {
            const rewritten = pendingRedirect.asked + location.slice(pendingRedirect.registered.length);
            pendingRedirect = null;
            return {...reply, headers: {...reply.headers, location: rewritten}};
          }
        },
      },
      expected: ['oauth21-17-b0273', 'oauth21-17-b0285', 'oauth21-17-b0130', 'oidc-core-b0112', 'rfc9700-b0101', 'oauth21-13-b0121', 'oauth21-13-b0133', 'oauth21-13-b0139', 'oauth21-13-b0260', 'oauth21-13-b0272', 'oauth21-13-b0493', 'oauth21-17-b0142', 'oauth21-17-b0149', 'oauth21-17-b0518', 'oidc-core-b0261', 'rfc9700-b0193', 'rfc9700-b0369']},
    {name: 'pkce-optional', description: 'an authorization server that issues codes without a code_challenge',
      mutate: {
        request(exchange) {
          const url = new URL(exchange.path, 'https://frontend');
          if (url.pathname === '/authorize' && !url.searchParams.has('code_challenge')) {
            url.searchParams.set('code_challenge', injectedChallenge);
            url.searchParams.set('code_challenge_method', 'S256');
            return {...exchange, path: url.pathname + url.search};
          }
          if (url.pathname === '/token') {
            const form = formBody(exchange.body);
            if (form.get('grant_type') === 'authorization_code' && !form.has('code_verifier')) {
              form.set('code_verifier', injectedVerifier);
              return {...exchange, body: Buffer.from(form.toString())};
            }
          }
        },
      },
      expected: ['oauth21-17-b0287', 'oauth21-13-b0273', 'oauth21-17-b0268', 'rfc7636-b0132', 'oauth21-13-b0240', 'oauth21-13-b0255', 'oauth21-13-b0445', 'oauth21-13-b0446', 'oauth21-13-b0447', 'oauth21-13-b0448', 'oauth21-17-b0253', 'oauth21-17-b0254', 'oauth21-17-b0461', 'oauth21-17-b0462', 'oauth21-17-b0463', 'oauth21-17-b0464', 'rfc7636-b0125']},
    {name: 'iss-missing', description: 'authorization responses without the iss parameter',
      mutate: {response(exchange, reply) {
        const location = reply.headers.location;
        if (typeof location !== 'string' || !location.startsWith('https://verifier.example/')) return;
        const url = new URL(location);
        url.searchParams.delete('iss');
        return {...reply, headers: {...reply.headers, location: url.href}};
      }},
      expected: ['rfc9207-b0033', 'rfc9207-b0034', 'rfc9207-b0039', 'oauth21-17-b0279', 'oauth21-13-b0266', 'oauth21-17-b0302', 'oauth21-13-b0288', 'cimd-03-b0089']},
    {name: 'no-challenge', description: 'a protected resource whose 401 responses carry no WWW-Authenticate challenge',
      mutate: {response: (exchange, reply) => exchange.path.startsWith('/mcp') && reply.status === 401 ? strip('www-authenticate')(exchange, reply) : reply},
      expected: ['rfc6750-b0094', 'oauth21-17-b0386', 'oauth21-13-b0370', 'rfc6750-b0095', 'oauth21-17-b0387', 'oauth21-13-b0371', 'rfc6750-b0121', 'mcp-as-discovery-b0005', 'rfc6750-b0104', 'oauth21-17-b0391', 'oauth21-13-b0375', 'oauth21-17-b0394', 'oauth21-13-b0378', 'oauth21-13-b0062', 'oauth21-13-b0343', 'oauth21-13-b0364', 'oauth21-13-b0369', 'oauth21-13-b0372', 'oauth21-13-b0373', 'oauth21-13-b0379', 'oauth21-13-b0385', 'oauth21-17-b0063', 'oauth21-17-b0359', 'oauth21-17-b0380', 'oauth21-17-b0385', 'oauth21-17-b0388', 'oauth21-17-b0389', 'oauth21-17-b0395', 'oauth21-17-b0401', 'rfc6750-b0096', 'rfc6750-b0101', 'rfc6750-b0105', 'rfc6750-b0148', 'rfc9068-b0067', 'rfc9068-b0072', 'rfc9068-b0074', 'rfc9728-b0085']},
    {name: 'token-in-query', description: 'a protected resource that accepts the access token as a query parameter',
      mutate: {request(exchange) {
        const url = new URL(exchange.path, 'https://frontend');
        if (url.pathname !== '/mcp' || !url.searchParams.has('access_token') || exchange.headers.authorization) return;
        const token = url.searchParams.get('access_token');
        url.searchParams.delete('access_token');
        return {...exchange, path: url.pathname + url.search, headers: {...exchange.headers, authorization: 'Bearer ' + token}};
      }},
      expected: ['oauth21-17-b0361', 'oauth21-13-b0345', 'rfc6750-b0172', 'rfc7662-b0161']},
    {name: 'cleartext-endpoint', description: 'metadata that publishes the introspection endpoint as an http URL',
      mutate: {response(exchange, reply) {
        if (!exchange.path.startsWith('/.well-known/oauth-authorization-server')) return;
        const body = jsonBody(reply.body);
        body.introspection_endpoint = body.introspection_endpoint.replace(/^https:/, 'http:');
        return {...reply, body: Buffer.from(JSON.stringify(body))};
      }},
      expected: ['oauth21-17-b0080', 'oauth21-13-b0078', 'mcp-security-b0014', 'rfc8414-b0047', 'rfc7662-b0043', 'rfc8414-b0075']},
  ];
}

function createHashSync(verifier) {
  return createHash('sha256').update(verifier).digest('base64url');
}

// Mutants of the complete deployment, one per optional feature: each breaks
// the feature's key requirement at the frontend, and is run with the charts
// that check that feature only (charts), so a stage of them stays short.
export function featureMutants() {
  const registrations = new Map(), assertionCache = new Map();
  const json = (reply, change) => {
    const body = jsonBody(reply.body);
    if (!body || typeof body !== 'object') return;
    change(body);
    return {...reply, body: Buffer.from(JSON.stringify(body))};
  };
  const pathOf = exchange => new URL(exchange.path, 'https://frontend').pathname;
  // The charts that leave the context a feature chart starts from (the
  // metadata, the registered clients), then the feature's.
  const withContext = name => ['server-discovery', 'server-registration', 'server-' + name];
  const decode = part => { try { return JSON.parse(Buffer.from(part, 'base64url').toString('utf8')); } catch { return undefined; } };
  return [
    {name: 'client-credentials-refresh', charts: withContext('client-credentials'),
      description: 'a token endpoint that also issues a refresh token for the client credentials grant',
      mutate: {response(exchange, reply) {
        if (pathOf(exchange) !== '/token' || reply.status !== 200 || formBody(exchange.body).get('grant_type') !== 'client_credentials') return;
        return json(reply, body => { body.refresh_token = 'mutant-refresh-token-for-a-service'; });
      }}},
    {name: 'hybrid-nonce-optional', charts: withContext('hybrid'),
      description: 'an authorization endpoint that answers a hybrid request without a nonce (the frontend supplies one)',
      mutate: {request(exchange) {
        const url = new URL(exchange.path, 'https://frontend');
        if (url.pathname !== '/authorize' || !/id_token/.test(url.searchParams.get('response_type') || '') || url.searchParams.has('nonce')) return;
        url.searchParams.set('nonce', 'mutant-supplied-nonce');
        return {...exchange, path: url.pathname + url.search};
      }}},
    {name: 'claims-ignored', charts: withContext('claims'),
      description: 'an authorization endpoint that drops the claims request parameter',
      mutate: {request(exchange) {
        const url = new URL(exchange.path, 'https://frontend');
        if (url.pathname !== '/authorize' || !url.searchParams.has('claims')) return;
        url.searchParams.delete('claims');
        return {...exchange, path: url.pathname + url.search};
      }}},
    {name: 'pairwise-public', charts: withContext('pairwise'),
      description: 'a registration endpoint that registers every client for public subject identifiers',
      mutate: {request(exchange) {
        if (pathOf(exchange) !== '/register' || exchange.method !== 'POST') return;
        const body = jsonBody(exchange.body);
        if (!body || body.subject_type !== 'pairwise') return;
        delete body.subject_type; delete body.sector_identifier_uri;
        return {...exchange, body: Buffer.from(JSON.stringify(body))};
      }}},
    {name: 'request-object-unverified', charts: withContext('request-object'),
      description: 'an authorization endpoint that reads a signed request object\'s parameters without checking its signature',
      mutate: {request(exchange) {
        const url = new URL(exchange.path, 'https://frontend');
        const request = url.searchParams.get('request');
        if (url.pathname !== '/authorize' || !request) return;
        const parts = request.split('.');
        if (parts.length !== 3) return;
        const claims = decode(parts[1]);
        if (!claims) return;
        url.searchParams.delete('request');
        for (const [name, value] of Object.entries(claims)) {
          if (['iss', 'aud', 'iat', 'exp', 'nbf', 'jti'].includes(name)) continue;
          url.searchParams.set(name, typeof value === 'string' ? value : JSON.stringify(value));
        }
        return {...exchange, path: url.pathname + url.search};
      }}},
    {name: 'configuration-open', charts: withContext('client-configuration'),
      description: 'a client configuration endpoint that answers a read without the registration access token',
      mutate: {
        request(exchange) {
          const path = pathOf(exchange);
          if (!path.startsWith('/register/') || exchange.headers.authorization) return;
          const token = registrations.get(path.slice('/register/'.length));
          if (token) return {...exchange, headers: {...exchange.headers, authorization: 'Bearer ' + token}};
        },
        response(exchange, reply) {
          if (pathOf(exchange) !== '/register' || reply.status !== 201) return;
          const body = jsonBody(reply.body);
          if (body?.client_id && body.registration_access_token) registrations.set(encodeURIComponent(body.client_id), body.registration_access_token);
        },
      }},
    {name: 'software-statement-ignored', charts: withContext('software-statement'),
      description: 'a registration endpoint that drops software statements',
      mutate: {request(exchange) {
        if (pathOf(exchange) !== '/register' || exchange.method !== 'POST') return;
        const body = jsonBody(exchange.body);
        if (!body || !body.software_statement) return;
        delete body.software_statement;
        return {...exchange, body: Buffer.from(JSON.stringify(body))};
      }}},
    {name: 'signed-metadata-tampered', charts: withContext('signed-metadata'),
      description: 'signed metadata whose signature does not verify',
      mutate: {response(exchange, reply) {
        if (!pathOf(exchange).startsWith('/.well-known/') || reply.status !== 200) return;
        return json(reply, body => {
          if (typeof body.signed_metadata !== 'string') return;
          const [header, payload] = body.signed_metadata.split('.');
          const claims = decode(payload);
          claims.mutated = true;
          body.signed_metadata = header + '.' + Buffer.from(JSON.stringify(claims)).toString('base64url') + '.' + body.signed_metadata.split('.')[2];
        });
      }}},
    {name: 'webfinger-cleartext', charts: withContext('webfinger'),
      description: 'a WebFinger answer that links the issuer by an http URL',
      mutate: {response(exchange, reply) {
        if (pathOf(exchange) !== '/.well-known/webfinger' || reply.status !== 200) return;
        return json(reply, body => { for (const link of body.links || []) if (typeof link.href === 'string') link.href = link.href.replace(/^https:/, 'http:'); });
      }}},
    {name: 'assertion-replay', charts: withContext('jwt-authentication'),
      description: 'a token endpoint that accepts a client assertion again (it answers the replay with the first response)',
      mutate: {
        request(exchange) {
          if (pathOf(exchange) !== '/token') return;
          const assertion = formBody(exchange.body).get('client_assertion');
          if (assertion && assertionCache.has(assertion)) return {...exchange, reply: assertionCache.get(assertion)};
        },
        response(exchange, reply) {
          if (pathOf(exchange) !== '/token' || reply.status !== 200) return;
          const assertion = formBody(exchange.body).get('client_assertion');
          if (assertion) assertionCache.set(assertion, reply);
        },
      }},
    {name: 'jsonp-any-callback', charts: withContext('revocation-jsonp'),
      description: 'a revocation endpoint that wraps its answer in any callback it is given',
      mutate: {
        request(exchange) {
          const url = new URL(exchange.path, 'https://frontend');
          const callback = url.searchParams.get('callback');
          if (url.pathname !== '/revoke' || !callback || /^[A-Za-z_$][\w$]*(\.[A-Za-z_$][\w$]*)*$/.test(callback)) return;
          url.searchParams.set('callback', 'mutantCallback');
          return {...exchange, path: url.pathname + url.search, headers: {...exchange.headers, 'x-mutant-callback': callback}};
        },
        response(exchange, reply) {
          const callback = exchange.headers['x-mutant-callback'];
          if (!callback) return;
          return {...reply, body: Buffer.from(Buffer.from(reply.body).toString('utf8').replace('mutantCallback', callback))};
        },
      }},
    {name: 'web-message-any-origin', charts: withContext('web-message'),
      description: 'a web_message response posted to any origin',
      mutate: {response(exchange, reply) {
        if (pathOf(exchange) !== '/authorize' && pathOf(exchange) !== '/consent') return;
        const text = Buffer.from(reply.body).toString('utf8');
        if (!text.includes('data-target-origin="')) return;
        return {...reply, body: Buffer.from(text.replace(/data-target-origin="[^"]*"/, 'data-target-origin="*"'))};
      }}},
    {name: 'introspection-bare', charts: [...withContext('authorization'), 'server-token', 'server-introspection', 'server-introspection-members'],
      description: 'an introspection endpoint that answers active without the optional members it claims',
      mutate: {response(exchange, reply) {
        if (pathOf(exchange) !== '/introspect' || reply.status !== 200) return;
        return json(reply, body => { for (const name of ['iat', 'jti', 'nbf', 'iss', 'token_type', 'sub', 'aud', 'username']) delete body[name]; });
      }}},
    {name: 'userinfo-unsigned', charts: withContext('encryption'),
      description: 'a UserInfo endpoint that answers a client registered for signed responses with plain JSON',
      mutate: {response(exchange, reply) {
        if (pathOf(exchange) !== '/userinfo' || reply.status !== 200 || !/jwt/.test(String(reply.headers['content-type']))) return;
        const parts = Buffer.from(reply.body).toString('utf8').split('.');
        const claims = parts.length === 3 ? decode(parts[1]) : undefined;
        if (!claims) return;
        return {...reply, headers: {...reply.headers, 'content-type': 'application/json'}, body: Buffer.from(JSON.stringify(claims))};
      }}},
  ].map(mutant => ({...mutant, expected: FEATURE_EXPECTED[mutant.name] || []}));
}
// The claims each feature mutant breaks (found by running it, each checked
// against the feature's key requirement).
const FEATURE_EXPECTED = {
  'client-credentials-refresh': ['oauth21-13-b0306', 'oauth21-17-b0320'],
  'hybrid-nonce-optional': ['oidc-core-b0297', 'oidc-core-b0322', 'oidc-core-b0337'],
  'claims-ignored': ['oidc-core-b0149', 'oidc-core-b0445', 'oidc-core-b0447', 'oidc-core-b0453', 'oidc-core-b0460', 'oidc-core-b0463', 'oidc-core-b0464', 'oidc-core-b0465', 'oidc-core-b0745'],
  'pairwise-public': ['oidc-core-b0630', 'oidc-core-b0632', 'oidc-core-b0636', 'oidc-registration-b0052', 'oidc-registration-b0053', 'oidc-registration-b0124'],
  'request-object-unverified': ['oidc-core-b0568', 'oidc-core-b0569', 'oidc-registration-b0060', 'oidc-registration-b0204'],
  'configuration-open': ['oidc-registration-b0113'],
  'software-statement-ignored': ['rfc7591-b0152', 'rfc7591-b0172', 'rfc7591-b0223', 'rfc7591-b0224', 'rfc7591-b0251', 'rfc7591-b0376'],
  'signed-metadata-tampered': ['rfc8414-b0085', 'rfc8414-b0086', 'rfc8414-b0087', 'rfc9728-b0065', 'rfc9728-b0066'],
  'webfinger-cleartext': ['oidc-discovery-b0033', 'oidc-discovery-b0034'],
  'assertion-replay': ['oidc-core-b0654', 'oidc-core-b0664'],
  'jsonp-any-callback': ['rfc7009-b0085'],
  'web-message-any-origin': ['rfc9700-b0142', 'rfc9700-b0420', 'rfc9700-b0421'],
  'introspection-bare': ['rfc7662-b0074', 'rfc7662-b0076', 'rfc7662-b0077', 'rfc7662-b0081', 'rfc7662-b0082', 'rfc7662-b0084'],
  'userinfo-unsigned': ['oidc-core-b0418', 'oidc-core-b0419', 'oidc-registration-b0057', 'oidc-registration-b0186'],
};
