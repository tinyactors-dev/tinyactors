// Where a service listens: a comma-separated list of addresses or interface
// names ("127.0.0.1,eth0"). exe.dev's proxy reaches the VM's ports from
// outside the VM; listening on loopback and on the VM's own interface serves
// it whichever it connects to, without listening on every interface (docker's
// bridges included) as 0.0.0.0 would.
import {networkInterfaces} from 'node:os';

export function addresses(spec) {
  const interfaces = networkInterfaces();
  return [...new Set(String(spec || '127.0.0.1').split(',').map(item => item.trim()).filter(Boolean).flatMap(item => {
    if (!interfaces[item]) return [item];
    const found = interfaces[item].filter(entry => entry.family === 'IPv4').map(entry => entry.address);
    if (!found.length) console.error(`interface ${item} has no IPv4 address; skipped`);
    return found;
  }))];
}

// Listen on every address; resolves when all listen, rejects on the first error.
export function listenAll(makeServer, port, spec) {
  return Promise.all(addresses(spec).map(host => new Promise((resolve, reject) => {
    const server = makeServer();
    server.once('error', reject);
    server.listen(port, host, () => { server.off('error', reject); resolve(server); });
  })));
}
