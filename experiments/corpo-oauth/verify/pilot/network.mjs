// The pilot's network: the verifier's Network (verify/probes.mjs) with the
// manners a run against a third party's production service needs. Every
// request goes through here; nothing else in a pilot run touches the network.
//
//  - a generic User-Agent that names no person, on every request;
//  - at most one request a second to each host (requests to one host are
//    serialized and spaced), and a budget per host: past it, a request is
//    refused locally (http.failed, code PILOT_BUDGET) and never sent;
//  - hosts outside the run's allow-list are refused locally (PILOT_HOST), and
//    github.com and api.github.com always are (the session's egress proxy
//    injects a token there);
//  - a host that answers 429, or 503 with Retry-After, or a page that asks
//    automated clients to stop, stops the run: every later request to any host
//    is refused locally (PILOT_STOPPED) and the run reports why;
//  - every exchange is logged (method, URL, status, time; no bodies, no
//    headers of the request) to a JSON lines file, so the report can count them.
//
// It also answers whether the path to a host is intercepted: a TLS proxy that
// re-terminates the connection (the cloud session's egress gateway) shows the
// verifier the proxy's certificate and TLS stack, not the target's. A host's
// path is intercepted when its certificate chains to a trust anchor that is not
// one of Node's built-in roots (tls.rootCertificates) but to one added by the
// environment (NODE_EXTRA_CA_CERTS). Then every TLS observation is the proxy's.
import tls from 'node:tls';
import {appendFileSync, mkdirSync, writeFileSync} from 'node:fs';
import {dirname} from 'node:path';
import {Network} from '../probes.mjs';

export const USER_AGENT = 'oauth-conformance-verifier-pilot/0.1 (protocol conformance check; no sign-in)';
const NEVER = ['github.com', 'api.github.com'];
const STOP_WORDS = /\b(automated (clients?|requests?|traffic)|bot traffic|too many requests|rate limit(ed)?|please (stop|slow down))\b/i;

export class PoliteNetwork extends Network {
  // budgets: {host: maximum requests}; a host absent from it is refused.
  constructor({budgets, log, intervalMs = 1000, ...options}) {
    super(options);
    this.budgets = budgets;
    this.used = {};
    this.intervalMs = intervalMs;
    this.queues = {};
    this.last = {};
    this.stopped = null;
    this.logFile = log;
    this.exchanges = [];
    this.recording = [];
    if (log) { mkdirSync(dirname(log), {recursive: true}); writeFileSync(log, ''); }
  }

  refuse(spec, code, error) {
    const label = spec.label === undefined ? {} : {label: spec.label};
    this.record({method: spec.method || 'HANDSHAKE', url: spec.url || `tls://${spec.host}:${spec.port}`, refused: code});
    return ['http.failed', {...label, url: spec.url || '', error, code}];
  }

  record(entry) {
    const line = {at: new Date().toISOString(), ...entry};
    this.exchanges.push(line);
    if (this.logFile) appendFileSync(this.logFile, JSON.stringify(line) + '\n');
  }

  // Run one exchange with a host: serialized, spaced, counted.
  schedule(host, work) {
    const previous = this.queues[host] || Promise.resolve();
    const next = previous.then(async () => {
      const wait = (this.last[host] || 0) + this.intervalMs - Date.now();
      if (wait > 0) await new Promise(resolve => setTimeout(resolve, wait));
      try { return await work(); } finally { this.last[host] = Date.now(); }
    });
    this.queues[host] = next.catch(() => {});
    return next;
  }

  admit(host) {
    if (this.stopped) return ['PILOT_STOPPED', 'the run stopped: ' + this.stopped];
    if (NEVER.includes(host) || !(host in this.budgets)) return ['PILOT_HOST', 'host ' + host + ' is not in the pilot run\'s allow-list'];
    if ((this.used[host] || 0) >= this.budgets[host]) return ['PILOT_BUDGET', 'the request budget for ' + host + ' (' + this.budgets[host] + ') is spent'];
    this.used[host] = (this.used[host] || 0) + 1;
    return null;
  }

  async request(spec) {
    let host;
    try { host = new URL(spec.url).hostname; } catch { return super.request(spec); }
    const headers = {...(spec.headers || {}), 'user-agent': USER_AGENT};
    return this.schedule(host, async () => {
      const refused = this.admit(host);
      if (refused) return this.refuse(spec, ...refused);
      const reply = await super.request({...spec, headers});
      const [kind, data] = reply;
      this.recording.push({kind: 'request', label: spec.label, method: spec.method, url: spec.url, reply});
      this.record({method: spec.method, url: redact(spec.url), status: kind === 'http.response' ? data.status : undefined, failed: kind === 'http.failed' ? data.code : undefined, elapsedMs: data.elapsedMs});
      if (kind === 'http.response') {
        if (data.headers['strict-transport-security']) (this.hsts ??= {})[host] = data.headers['strict-transport-security'];
        const retry = data.headers['retry-after'];
        if (data.status === 429 || (data.status === 503 && retry) || (data.status >= 400 && STOP_WORDS.test(String(data.body || '').slice(0, 4000)))) {
          this.stopped = `${host} answered ${data.status}${retry ? ' (Retry-After ' + retry + ')' : ''} to ${spec.method} ${redact(spec.url)}`;
        }
      }
      return reply;
    });
  }

  async handshake(spec) {
    return this.schedule(spec.host, async () => {
      const refused = this.admit(spec.host);
      if (refused) return ['tls.result', {...(spec.label === undefined ? {} : {label: spec.label}), accepted: false, error: refused[0] + ': ' + refused[1]}];
      const reply = await super.handshake(spec);
      this.recording.push({kind: 'handshake', label: spec.label, host: spec.host, reply});
      this.record({method: 'HANDSHAKE', url: `tls://${spec.host}:${spec.port}`, accepted: reply[1].accepted, protocol: reply[1].protocol});
      return reply;
    });
  }

  // One handshake that trusts only Node's built-in roots: does the host's
  // certificate chain to a public root, or to one the environment added?
  async path(host, port = 443) {
    return this.schedule(host, async () => {
      const refused = this.admit(host);
      if (refused) return {host, observed: false, reason: refused[1]};
      const result = await new Promise(resolve => {
        const socket = tls.connect({host, port, servername: host, ca: tls.rootCertificates, rejectUnauthorized: false});
        const timer = setTimeout(() => { socket.destroy(); resolve({error: 'timed out'}); }, this.timeoutMs);
        socket.once('secureConnect', () => {
          clearTimeout(timer);
          const certificate = socket.getPeerCertificate(true);
          const chain = [];
          for (let at = certificate, seen = new Set(); at && at.subject && !seen.has(at.fingerprint256); at = at.issuerCertificate) {
            seen.add(at.fingerprint256);
            chain.push({subject: at.subject.CN || at.subject.O || '', issuer: at.issuer?.CN || at.issuer?.O || ''});
          }
          resolve({publicRoot: socket.authorized, authorizationError: socket.authorizationError ? String(socket.authorizationError) : undefined, protocol: socket.getProtocol(), chain});
          socket.destroy();
        });
        socket.once('error', error => { clearTimeout(timer); resolve({error: String(error.code || error.message)}); });
      });
      this.record({method: 'HANDSHAKE', url: `tls://${host}:${port}`, purpose: 'path', publicRoot: result.publicRoot});
      const path = {host, observed: !result.error, intercepted: result.error ? undefined : !result.publicRoot, ...result};
      this.recording.push({kind: 'path', host, reply: path});
      return path;
    });
  }

  // Every reply this network gave, for ReplayNetwork: a judgement changed
  // after a run is re-judged from the recording, sending nothing again.
  save(file) { writeFileSync(file, JSON.stringify(this.recording, null, 1) + '\n'); }

  summary() {
    return {used: {...this.used}, budgets: {...this.budgets}, stopped: this.stopped, exchanges: this.exchanges.length};
  }
}

// Query values that could be codes or tokens are not logged.
function redact(url) {
  try {
    const parsed = new URL(url);
    for (const name of ['code', 'token', 'code_verifier', 'subject_token', 'device_code']) if (parsed.searchParams.has(name)) parsed.searchParams.set(name, '...');
    return parsed.href;
  } catch { return url; }
}

// A network that answers from a recording (PoliteNetwork.save) and sends
// nothing: a request gets the reply recorded for the same label and method
// (in order), a path check the recorded path. A request the recording lacks
// fails with PILOT_REPLAY (a new case needs a live run).
export class ReplayNetwork {
  constructor(recording) {
    this.recording = recording.map(entry => ({...entry, used: false}));
    this.budgets = {};
    this.used = {};
    this.stopped = null;
    this.exchanges = [];
    this.hsts = {};
    for (const entry of recording) {
      if (entry.kind !== 'request' || entry.reply[0] !== 'http.response') continue;
      const value = entry.reply[1].headers['strict-transport-security'];
      if (value) this.hsts[new URL(entry.url).hostname] = value;
    }
  }
  take(match) {
    const entry = this.recording.find(candidate => !candidate.used && match(candidate));
    if (entry) { entry.used = true; this.exchanges.push(entry); }
    return entry;
  }
  async request(spec) {
    const entry = this.take(candidate => candidate.kind === 'request' && candidate.label === spec.label && candidate.method === spec.method && new URL(candidate.url).host === new URL(spec.url).host);
    if (!entry) return ['http.failed', {...(spec.label === undefined ? {} : {label: spec.label}), url: spec.url, error: 'not in the recording', code: 'PILOT_REPLAY'}];
    return [entry.reply[0], {...entry.reply[1], url: spec.url}];
  }
  async handshake(spec) {
    const entry = this.take(candidate => candidate.kind === 'handshake' && candidate.label === spec.label && candidate.host === spec.host);
    return entry ? entry.reply : ['tls.result', {...(spec.label === undefined ? {} : {label: spec.label}), accepted: false, error: 'PILOT_REPLAY: not in the recording'}];
  }
  async path(host) {
    const entry = this.take(candidate => candidate.kind === 'path' && candidate.host === host);
    return entry ? entry.reply : {host, observed: false, reason: 'not in the recording'};
  }
  summary() { return {used: {}, budgets: {}, stopped: null, exchanges: 0, replayed: this.exchanges.length}; }
}
