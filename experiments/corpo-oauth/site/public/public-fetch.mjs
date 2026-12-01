// Reaching this host's own public URL from inside the VM. exe.dev's
// /etc/hosts maps the VM's name to its private address, where port 443 is
// closed; the public URL is served by exe.dev's proxy at the name's public
// address. A run that talks to this host as the internet does (the stand-in
// target, the proof client, the person bot) dials that address, with the
// name as the TLS server name and Host: the same path a request from outside
// takes, through the proxy and the front.
import https from 'node:https';
import {Resolver} from 'node:dns/promises';

const cache = new Map();

/** The public IPv4 address of a host name, from a public resolver (not /etc/hosts). */
export async function publicAddress(host) {
  if (!cache.has(host)) {
    const resolver = new Resolver();
    resolver.setServers(['1.1.1.1', '8.8.8.8']);
    cache.set(host, resolver.resolve4(host).then(addresses => addresses[0]));
  }
  return cache.get(host);
}

/** verify/probes.mjs Network's connect map for the origin's host. */
export async function connectMap(origin) {
  const {hostname, port} = new URL(origin);
  return {[`${hostname}:${port || 443}`]: `${await publicAddress(hostname)}:${port || 443}`};
}

/** fetch(url, init) for URLs of the origin, dialing its public address; no
    redirect is followed (init.redirect is always manual). Other URLs: fetch. */
export function publicFetcher(origin) {
  const {hostname} = new URL(origin);
  return async (url, init = {}) => {
    const target = new URL(String(url));
    if (target.hostname !== hostname) return fetch(target, {...init, redirect: 'manual'});
    const address = await publicAddress(hostname);
    const headers = {};
    new Headers(init.headers || {}).forEach((value, key) => { headers[key] = value; });
    const body = init.body === undefined || init.body === null ? null : Buffer.from(String(init.body));
    if (body) headers['content-length'] = String(body.length);
    return new Promise((resolve, reject) => {
      const request = https.request({host: address, servername: hostname, port: target.port || 443, method: init.method || 'GET', path: target.pathname + target.search, headers: {host: target.host, ...headers}, agent: false, timeout: 30000}, response => {
        const chunks = [];
        response.on('data', chunk => chunks.push(chunk));
        response.on('end', () => {
          const out = new Headers();
          for (let index = 0; index < response.rawHeaders.length; index += 2) out.append(response.rawHeaders[index], response.rawHeaders[index + 1]);
          const status = response.statusCode;
          resolve(new Response([101, 204, 205, 304].includes(status) ? null : Buffer.concat(chunks), {status, headers: out}));
        });
      });
      request.on('timeout', () => request.destroy(Error('timeout')));
      request.on('error', reject);
      request.end(body || undefined);
    });
  };
}
