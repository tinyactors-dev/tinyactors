// The verifier's probes (verify/contracts/processors.xml, kind="probe"): generic
// I/O processors that perform real I/O and report what they observed. They never
// judge: the charts do. Shared by the server and the client verifier.
//
// Every probe is an object { perform(event, data, context) -> [replyEvent, replyData] }.
// The run (verify/run.mjs) validates both sides against the contract.
import http from 'node:http';
import https from 'node:https';
import tls from 'node:tls';
import {createHash, createHmac, createPublicKey, createCipheriv, createDecipheriv, generateKeyPairSync, privateDecrypt, publicEncrypt, randomBytes, sign as signData, timingSafeEqual, verify as verifySignature, randomUUID, constants} from 'node:crypto';

// The network the probes see. `ca` is a list of PEM trust anchors (none: the
// system's roots). `connect` maps an address's "host:port" to the "host:port"
// actually dialed, like curl's --connect-to: the URL, the Host header and the
// TLS server name stay the target's, only the socket goes elsewhere.
export class Network {
  constructor({ca = [], connect = {}, timeoutMs = 15000} = {}) {
    this.ca = ca.length ? ca : undefined;
    this.connect = connect;
    this.timeoutMs = timeoutMs;
  }

  dial(host, port) {
    const mapped = this.connect[`${host}:${port}`];
    if (!mapped) return {host, port};
    const at = mapped.lastIndexOf(':');
    return {host: mapped.slice(0, at), port: Number(mapped.slice(at + 1))};
  }

  // One HTTP exchange, as the http probe's contract says. Never follows a
  // redirect, keeps no cookies, uses a fresh connection (so the TLS session
  // reported is this request's).
  async request(spec) {
    const started = Date.now();
    let url;
    try { url = new URL(spec.url); } catch { return ['http.failed', {url: spec.url, error: 'not a URL', code: 'INVALID_URL'}]; }
    const secure = url.protocol === 'https:';
    if (!secure && url.protocol !== 'http:') return ['http.failed', {url: spec.url, error: 'unsupported scheme', code: 'UNSUPPORTED_SCHEME'}];
    const headers = {};
    for (const [name, value] of Object.entries(spec.headers || {})) headers[name.toLowerCase()] = value;
    let body;
    if (spec.form) {
      body = new URLSearchParams(spec.form).toString();
      headers['content-type'] ??= 'application/x-www-form-urlencoded';
    } else if (spec.json !== undefined) {
      body = JSON.stringify(spec.json);
      headers['content-type'] ??= 'application/json';
    } else if (spec.body !== undefined) body = spec.body;
    if (spec.basic) headers.authorization = 'Basic ' + Buffer.from(formEncode(spec.basic.username) + ':' + formEncode(spec.basic.password)).toString('base64');
    if (spec.bearer) headers.authorization = 'Bearer ' + spec.bearer;
    if (body !== undefined) headers['content-length'] = String(Buffer.byteLength(body));
    const port = Number(url.port || (secure ? 443 : 80));
    const destination = this.dial(url.hostname.replace(/^\[|\]$/g, ''), port);
    headers.host = url.host;
    const options = {
      method: spec.method, host: destination.host, port: destination.port, path: url.pathname + url.search,
      headers, agent: false, timeout: this.timeoutMs,
      ...(secure ? {servername: isIPAddress(url.hostname) ? undefined : url.hostname, ca: this.ca, rejectUnauthorized: true, checkServerIdentity: (_host, cert) => tls.checkServerIdentity(url.hostname.replace(/^\[|\]$/g, ''), cert)} : {}),
    };
    return new Promise(resolve => {
      const label = spec.label === undefined ? {} : {label: spec.label};
      const fail = (error) => resolve(['http.failed', {...label, url: spec.url, error: String(error.message || error), code: String(error.code || 'ERROR')}]);
      let request;
      try { request = (secure ? https : http).request(options); } catch (error) { fail(error); return; }
      const deadline = setTimeout(() => { request.destroy(Object.assign(Error('timed out'), {code: 'TIMEOUT'})); }, this.timeoutMs);
      request.on('error', error => { clearTimeout(deadline); fail(error); });
      request.on('response', response => {
        const chunks = [];
        let size = 0;
        response.on('data', chunk => { size += chunk.length; if (size <= 1 << 20) chunks.push(chunk); });
        response.on('error', error => { clearTimeout(deadline); fail(error); });
        response.on('end', () => {
          clearTimeout(deadline);
          const text = Buffer.concat(chunks).toString('utf8');
          const joined = {}, cookies = [];
          for (let index = 0; index < response.rawHeaders.length; index += 2) {
            const name = response.rawHeaders[index].toLowerCase(), value = response.rawHeaders[index + 1];
            if (name === 'set-cookie') cookies.push(value);
            else joined[name] = name in joined ? joined[name] + ', ' + value : value;
          }
          const reply = {...label, url: spec.url, status: response.statusCode, headers: joined, cookies, body: text, elapsedMs: Date.now() - started};
          if (joined['content-type']) reply.contentType = joined['content-type'];
          try { reply.json = JSON.parse(text); } catch { /* not JSON */ }
          if (secure) reply.tls = sessionOf(response.socket);
          resolve(['http.response', reply]);
        });
      });
      if (body !== undefined) request.write(body);
      request.end();
    });
  }

  async handshake(spec) {
    const label = spec.label === undefined ? {} : {label: spec.label};
    const destination = this.dial(spec.host, spec.port);
    const servername = spec.servername ?? spec.host;
    return new Promise(resolve => {
      let socket;
      const done = (reply) => { socket?.destroy(); resolve(['tls.result', {...label, ...reply}]); };
      try {
        socket = tls.connect({
          host: destination.host, port: destination.port, servername: isIPAddress(servername) ? undefined : servername,
          ca: this.ca, rejectUnauthorized: false, minVersion: spec.minVersion, maxVersion: spec.maxVersion,
          ...(spec.ciphers ? {ciphers: spec.ciphers} : {}),
          checkServerIdentity: (_host, cert) => tls.checkServerIdentity(servername, cert),
        });
      } catch (error) { done({accepted: false, error: String(error.message)}); return; }
      const deadline = setTimeout(() => done({accepted: false, error: 'timed out'}), this.timeoutMs);
      socket.once('secureConnect', () => {
        clearTimeout(deadline);
        done({accepted: true, ...sessionOf(socket)});
      });
      socket.once('error', error => { clearTimeout(deadline); done({accepted: false, error: String(error.code || error.message)}); });
    });
  }
}

function isIPAddress(name) { return /^[\d.]+$/.test(name) || name.includes(':') || name.startsWith('['); }

// RFC 6749 2.3.1: client_secret_basic encodes both parts with
// application/x-www-form-urlencoded first.
function formEncode(value) { return encodeURIComponent(value).replace(/%20/g, '+'); }

function sessionOf(socket) {
  const session = {protocol: socket.getProtocol() || '', cipher: socket.getCipher()?.name || '', authorized: socket.authorized === true};
  if (socket.authorizationError) session.authorizationError = String(socket.authorizationError);
  const certificate = socket.getPeerCertificate();
  if (certificate && certificate.subject) {
    session.certificate = {
      subject: Object.entries(certificate.subject).map(([k, v]) => k + '=' + v).join(', '),
      issuer: Object.entries(certificate.issuer || {}).map(([k, v]) => k + '=' + v).join(', '),
      validFrom: certificate.valid_from, validTo: certificate.valid_to, fingerprint256: certificate.fingerprint256,
    };
    if (certificate.subjectaltname) session.certificate.subjectaltname = certificate.subjectaltname;
  }
  return session;
}

const base64url = buffer => Buffer.from(buffer).toString('base64url');

export function httpProbe(network) {
  return {perform: (event, data) => network.request(data)};
}

export function tlsProbe(network) {
  return {perform: (event, data) => network.handshake(data)};
}

export function clockProbe({now = () => Date.now()} = {}) {
  return {perform(event, data) {
    const milliseconds = now();
    return ['clock.now.ok', {...labelOf(data), seconds: Math.floor(milliseconds / 1000), milliseconds}];
  }};
}

function labelOf(data) { return data && data.label !== undefined ? {label: data.label} : {}; }

const HASHES = {'SHA-256': 'sha256', 'SHA-384': 'sha384', 'SHA-512': 'sha512'};
const JWS_ALGORITHMS = {
  RS256: {hash: 'sha256', kty: 'RSA'}, RS384: {hash: 'sha384', kty: 'RSA'}, RS512: {hash: 'sha512', kty: 'RSA'},
  PS256: {hash: 'sha256', kty: 'RSA', pss: true}, PS384: {hash: 'sha384', kty: 'RSA', pss: true}, PS512: {hash: 'sha512', kty: 'RSA', pss: true},
  ES256: {hash: 'sha256', kty: 'EC', crv: 'P-256'}, ES384: {hash: 'sha384', kty: 'EC', crv: 'P-384'}, ES512: {hash: 'sha512', kty: 'EC', crv: 'P-521'},
  EdDSA: {hash: null, kty: 'OKP'},
};

export function cryptoProbe() {
  const keys = new Map();
  return {perform(event, data) {
    const label = labelOf(data);
    switch (event) {
      case 'crypto.key.generate': {
        const keyId = 'verifier-' + randomUUID();
        const pair = data.kty === 'EC' ? generateKeyPairSync('ec', {namedCurve: 'P-256'}) : generateKeyPairSync('rsa', {modulusLength: 2048});
        keys.set(keyId, pair.privateKey);
        const alg = data.alg || (data.kty === 'EC' ? 'ES256' : data.use === 'enc' ? 'RSA-OAEP-256' : 'RS256');
        return ['crypto.key.generated', {...label, keyId, jwk: {...pair.publicKey.export({format: 'jwk'}), kid: keyId, use: data.use, alg}}];
      }
      case 'crypto.jws.sign':
        return ['crypto.jws.signed', {...label, jws: signJWS(data, keys)}];
      case 'crypto.jwe.decrypt':
        return ['crypto.jwe.decrypted', {...label, ...decryptJWE(data, keys)}];
      case 'crypto.jwe.encrypt':
        return ['crypto.jwe.encrypted', {...label, jwe: encryptJWE(data)}];
      case 'crypto.pkce': {
        const verifier = base64url(randomBytes(32));
        return ['crypto.pkce.ok', {...label, verifier, challenge: base64url(createHash('sha256').update(verifier).digest()), method: 'S256'}];
      }
      case 'crypto.random':
        return ['crypto.random.ok', {...label, value: base64url(randomBytes(data.bytes))}];
      case 'crypto.hash': {
        const digest = createHash(HASHES[data.algorithm]).update(data.value, 'utf8').digest();
        return ['crypto.hash.ok', {...label, digest: base64url(data.half ? digest.subarray(0, digest.length / 2) : digest)}];
      }
      case 'crypto.jws.verify':
        return ['crypto.jws.verified', {...label, ...verifyJWS(data.jws, data.jwks, data.algorithms)}];
      case 'crypto.jwk.thumbprint':
        return ['crypto.jwk.thumbprint.ok', {...label, thumbprint: thumbprint(data.jwk)}];
      default: throw Error('crypto: unknown request ' + event);
    }
  }};
}

function decodePart(part) {
  try {
    const value = JSON.parse(Buffer.from(part, 'base64url').toString('utf8'));
    return value && typeof value === 'object' && !Array.isArray(value) ? value : undefined;
  } catch { return undefined; }
}

export function verifyJWS(jws, jwks, algorithms) {
  const parts = typeof jws === 'string' ? jws.split('.') : [];
  if (parts.length !== 3) return {valid: false, error: 'not a compact JWS'};
  const header = decodePart(parts[0]), payload = decodePart(parts[1]);
  const result = {valid: false};
  if (header) result.header = header;
  if (payload) result.payload = payload;
  if (!header) return {...result, error: 'header does not decode'};
  if (header.kid !== undefined) result.kid = String(header.kid);
  const algorithm = JWS_ALGORITHMS[header.alg];
  if (!algorithm || !algorithms.includes(header.alg)) return {...result, error: `alg ${header.alg} not accepted`};
  if (!payload) return {...result, error: 'payload does not decode'};
  const keys = (Array.isArray(jwks?.keys) ? jwks.keys : []).filter(key =>
    key.kty === algorithm.kty && (header.kid === undefined || key.kid === header.kid) && (!key.use || key.use === 'sig') && (!key.alg || key.alg === header.alg));
  if (!keys.length) return {...result, error: 'no key in the JWK set for kid ' + header.kid};
  const signed = Buffer.from(parts[0] + '.' + parts[1]);
  const signature = Buffer.from(parts[2], 'base64url');
  for (const jwk of keys) {
    try {
      const key = createPublicKey({key: jwk, format: 'jwk'});
      const options = algorithm.pss ? {key, padding: constants.RSA_PKCS1_PSS_PADDING, saltLength: Number(header.alg.slice(2)) / 8} : algorithm.kty === 'EC' ? {key, dsaEncoding: 'ieee-p1363'} : key;
      if (verifySignature(algorithm.hash, signed, options, signature)) return {...result, valid: true};
    } catch { /* a key that does not import is not this token's key */ }
  }
  return {...result, error: 'signature does not verify'};
}

function thumbprint(jwk) {
  const members = {RSA: ['e', 'kty', 'n'], EC: ['crv', 'kty', 'x', 'y'], OKP: ['crv', 'kty', 'x'], oct: ['k', 'kty']}[jwk.kty];
  if (!members) throw Error('crypto: unknown key type ' + jwk.kty);
  const canonical = '{' + members.map(name => JSON.stringify(name) + ':' + JSON.stringify(jwk[name])).join(',') + '}';
  return base64url(createHash('sha256').update(canonical).digest());
}

const LISTENER_MAX_BODY=65536;

/** The listener probe (verify/contracts/processors.xml, listener), for client
    verification: each listener.open serves a new endpoint at a host name of
    its own, with the certificate the chart chose (trusted: from the test CA
    the client under test trusts; untrusted: self-signed; wrong-host: from the
    CA, for another host; cleartext: no TLS at all). Its label names it. Each
    request is delivered as listener.request to the chart that opened it,
    which answers with listener.respond; a TLS handshake the client aborts is
    delivered as listener.handshake-failed (what the client's TLS stack
    refused shows here and nowhere else). */
export class Listeners {
  constructor({pki,address='127.0.0.1',timeoutMs=30000}) {
    this.pki=pki;this.address=address;this.timeoutMs=timeoutMs;
    this.servers=new Map();this.pending=new Map();this.counter=0;this.log=[];
  }
  /** Every open listener: name -> {origin, port, certificate, host}. */
  open(){return Object.fromEntries([...this.servers].map(([name,s])=>[name,{origin:s.origin,port:s.port,certificate:s.certificate,host:s.host}]))}
  /** Where a host name and port of a listener really are (the clients' DNS). */
  route(hostname,port){for(const s of this.servers.values())if(s.host===hostname&&(String(s.port)===String(port)||s.defaultPort&&(port===''||String(port)===(s.certificate==='cleartext'?'80':'443'))))return{address:this.address,port:s.port,cleartext:s.certificate==='cleartext'};return null}
  async perform(event,data,context) {
    const label=data&&data.label!==undefined?{label:data.label}:{};
    if(event==='listener.open'){const opened=await this.start(data,context);return['listener.opened',{...label,listener:opened.name,url:opened.origin+(data.path||'/')}]}
    if(event==='listener.respond'){this.respond(data);return['listener.responded',{...label,id:data.id}]}
    if(event==='listener.close'){await this.stop(data.listener);return['listener.closed',{...label,listener:data.listener}]}
    throw Error('listener: unknown request '+event);
  }
  async start({label,certificate='trusted',host=null,defaultPort=false},context) {
    const name=label||'listener-'+(this.servers.size+1);
    if(this.servers.has(name))await this.stop(name);
    const hostname=host||(!label||name==='main'?this.pki.host:name+'.'+this.pki.host);
    const handler=(req,res)=>this.request(name,req,res);
    const server=certificate==='cleartext'?http.createServer(handler):https.createServer({...this.pki[certificate],minVersion:'TLSv1.2'},handler);
    const record={server,context,certificate,host:hostname,origin:null,port:0,sockets:new Set(),name,defaultPort};
    server.on('connection',socket=>{record.sockets.add(socket);socket.on('close',()=>record.sockets.delete(socket))});
    server.on('secureConnection',socket=>{record.sockets.add(socket);socket.on('close',()=>record.sockets.delete(socket))});
    server.on('tlsClientError',error=>{const data={listener:name,reason:String(error.code||'ERROR'),message:String(error.message).slice(0,200)};this.log.push({kind:'handshake-failed',...data});context.deliver('listener.handshake-failed',data)});
    await new Promise((resolve,reject)=>{server.once('error',reject);server.listen(0,this.address,resolve)});
    // A listener at the default port is reached by its host name alone; the
    // clients' DNS (route) sends it to the port it really listens on.
    record.port=server.address().port;record.origin=(certificate==='cleartext'?'http://':'https://')+hostname+(defaultPort?'':':'+record.port);
    this.servers.set(name,record);
    return record;
  }
  async request(name,req,res) {
    const record=this.servers.get(name);if(!record){res.writeHead(503);res.end();return}
    const chunks=[];let size=0;
    for await(const chunk of req){size+=chunk.length;if(size>LISTENER_MAX_BODY){res.writeHead(413);res.end();return}chunks.push(chunk)}
    const id='r'+(++this.counter)+'-'+randomBytes(16).toString('base64url');
    const headers=Object.fromEntries(Object.entries(req.headers).map(([k,v])=>[k,Array.isArray(v)?v.join(', '):String(v)]));
    const tls=req.socket.encrypted?{protocol:String(req.socket.getProtocol()),cipher:String(req.socket.getCipher()?.name||''),authorized:!!req.socket.authorized}:undefined;
    this.log.push({kind:'request',listener:name,method:req.method,url:req.url});
    const timer=setTimeout(()=>{if(this.pending.delete(id)){res.writeHead(504,{'Content-Type':'text/plain'});res.end('The verifier did not answer')}},this.timeoutMs);
    this.pending.set(id,{res,timer});
    record.context.deliver('listener.request',{listener:name,id,method:req.method,url:req.url,headers,body:Buffer.concat(chunks).toString('utf8'),...(tls?{tls}:{})});
  }
  respond({id,status=200,headers={},body=''}) {
    const pending=this.pending.get(id);if(!pending)throw Error('listener: no request '+id+' is waiting');
    this.pending.delete(id);clearTimeout(pending.timer);
    pending.res.writeHead(status,headers);pending.res.end(body??'');
  }
  async stop(name) {
    const record=this.servers.get(name);if(!record)return;this.servers.delete(name);
    for(const socket of record.sockets)socket.destroy();
    await new Promise(resolve=>record.server.close(()=>resolve()));
  }
  async close(){for(const [id,p] of this.pending){clearTimeout(p.timer);try{p.res.writeHead(503);p.res.end()}catch{}this.pending.delete(id)}for(const name of [...this.servers.keys()])await this.stop(name)}
}

/** The listener probe of verify/run.mjs: Listeners with one certificate, the
    run's own ({key, cert}), at publicHost. Client verification
    (verify/run-client.mjs) gives Listeners a whole test PKI instead. */
export function listenerProbe({key, cert, host = '127.0.0.1', publicHost = 'localhost'} = {}) {
  const listeners = new Listeners({pki: key && cert ? {host: publicHost, trusted: {key, cert}} : {host: publicHost}, address: host});
  return {
    perform(event, data, context) {
      if (event === 'listener.open' && !(key && cert)) throw Error('listener: the run has no certificate for its endpoints');
      return listeners.perform(event, data, context);
    },
    close() { listeners.close(); },
    listeners,
  };
}

// --- JOSE for the verifier's own messages ------------------------------------
const b64 = value => Buffer.from(typeof value === 'string' ? value : JSON.stringify(value)).toString('base64url');

function signJWS({keyId, secret, header, payload}, keys) {
  const input = b64(header) + '.' + b64(payload);
  const alg = header.alg;
  let signature;
  if (alg === 'none') signature = Buffer.alloc(0);
  else if (/^HS(256|384|512)$/.test(alg)) {
    if (typeof secret !== 'string') throw Error('crypto: ' + alg + ' needs a secret');
    signature = createHmac('sha' + alg.slice(2), secret).update(input).digest();
  } else {
    const key = keys.get(keyId);
    if (!key) throw Error('crypto: no key ' + keyId);
    const algorithm = JWS_ALGORITHMS[alg];
    if (!algorithm) throw Error('crypto: cannot sign with ' + alg);
    signature = signData(algorithm.hash, Buffer.from(input), algorithm.pss ? {key, padding: constants.RSA_PKCS1_PSS_PADDING, saltLength: Number(alg.slice(2)) / 8}
      : algorithm.kty === 'EC' ? {key, dsaEncoding: 'ieee-p1363'} : key);
  }
  return input + '.' + signature.toString('base64url');
}

const CONTENT = {
  'A128CBC-HS256': {cbc: true, bytes: 32, hash: 'sha256'}, 'A192CBC-HS384': {cbc: true, bytes: 48, hash: 'sha384'}, 'A256CBC-HS512': {cbc: true, bytes: 64, hash: 'sha512'},
  'A128GCM': {bytes: 16}, 'A192GCM': {bytes: 24}, 'A256GCM': {bytes: 32},
};

function contentDecrypt(enc, cek, iv, ciphertext, tag, aad) {
  const content = CONTENT[enc];
  if (!content) throw Error('enc ' + enc + ' not supported');
  if (content.cbc) {
    const half = content.bytes / 2, macKey = cek.subarray(0, half), encKey = cek.subarray(half);
    const length = Buffer.alloc(8); length.writeBigUInt64BE(BigInt(aad.length * 8));
    const mac = createHmac(content.hash, macKey).update(Buffer.concat([aad, iv, ciphertext, length])).digest().subarray(0, half);
    if (mac.length !== tag.length || !timingSafeEqual(mac, tag)) throw Error('authentication tag does not match');
    const decipher = createDecipheriv(`aes-${half * 8}-cbc`, encKey, iv);
    return Buffer.concat([decipher.update(ciphertext), decipher.final()]);
  }
  const decipher = createDecipheriv(`aes-${content.bytes * 8}-gcm`, cek, iv);
  decipher.setAAD(aad); decipher.setAuthTag(tag);
  return Buffer.concat([decipher.update(ciphertext), decipher.final()]);
}

function contentEncrypt(enc, cek, plaintext, aad) {
  const content = CONTENT[enc];
  if (!content) throw Error('crypto: enc ' + enc + ' not supported');
  if (content.cbc) {
    const half = content.bytes / 2, iv = randomBytes(16);
    const cipher = createCipheriv(`aes-${half * 8}-cbc`, cek.subarray(half), iv);
    const ciphertext = Buffer.concat([cipher.update(plaintext), cipher.final()]);
    const length = Buffer.alloc(8); length.writeBigUInt64BE(BigInt(aad.length * 8));
    const tag = createHmac(content.hash, cek.subarray(0, half)).update(Buffer.concat([aad, iv, ciphertext, length])).digest().subarray(0, half);
    return {iv, ciphertext, tag};
  }
  const iv = randomBytes(12);
  const cipher = createCipheriv(`aes-${content.bytes * 8}-gcm`, cek, iv);
  cipher.setAAD(aad);
  const ciphertext = Buffer.concat([cipher.update(plaintext), cipher.final()]);
  return {iv, ciphertext, tag: cipher.getAuthTag()};
}

function decryptJWE({keyId, secret, jwe}, keys) {
  const parts = typeof jwe === 'string' ? jwe.split('.') : [];
  if (parts.length !== 5) return {valid: false, error: 'not a compact JWE'};
  let header;
  try { header = JSON.parse(Buffer.from(parts[0], 'base64url').toString('utf8')); } catch { return {valid: false, error: 'header does not decode'}; }
  try {
    let cek;
    if (header.alg === 'dir') {
      if (typeof secret !== 'string') throw Error('dir needs the shared secret');
      cek = createHash(CONTENT[header.enc]?.bytes > 32 ? 'sha512' : 'sha256').update(secret).digest().subarray(0, CONTENT[header.enc]?.bytes);
    } else if (header.alg === 'RSA-OAEP' || header.alg === 'RSA-OAEP-256') {
      const key = keys.get(keyId);
      if (!key) throw Error('no key ' + keyId);
      cek = privateDecrypt({key, padding: constants.RSA_PKCS1_OAEP_PADDING, oaepHash: header.alg === 'RSA-OAEP' ? 'sha1' : 'sha256'}, Buffer.from(parts[1], 'base64url'));
    } else throw Error('alg ' + header.alg + ' not supported');
    const plaintext = contentDecrypt(header.enc, cek, Buffer.from(parts[2], 'base64url'), Buffer.from(parts[3], 'base64url'), Buffer.from(parts[4], 'base64url'), Buffer.from(parts[0], 'ascii'));
    return {valid: true, header, plaintext: plaintext.toString('utf8')};
  } catch (error) { return {valid: false, header, error: String(error.message || error)}; }
}

function encryptJWE({jwk, alg, enc, plaintext, header = {}}) {
  if (alg !== 'RSA-OAEP' && alg !== 'RSA-OAEP-256') throw Error('crypto: cannot encrypt with ' + alg);
  const content = CONTENT[enc];
  if (!content) throw Error('crypto: enc ' + enc + ' not supported');
  const cek = randomBytes(content.bytes);
  const protectedHeader = b64({...header, alg, enc, ...(jwk.kid ? {kid: jwk.kid} : {})});
  const encryptedKey = publicEncrypt({key: createPublicKey({key: jwk, format: 'jwk'}), padding: constants.RSA_PKCS1_OAEP_PADDING, oaepHash: alg === 'RSA-OAEP' ? 'sha1' : 'sha256'}, cek);
  const {iv, ciphertext, tag} = contentEncrypt(enc, cek, Buffer.from(plaintext, 'utf8'), Buffer.from(protectedHeader, 'ascii'));
  return [protectedHeader, encryptedKey.toString('base64url'), iv.toString('base64url'), ciphertext.toString('base64url'), tag.toString('base64url')].join('.');
}
