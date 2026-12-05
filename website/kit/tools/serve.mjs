// Serves a built site as Cloudflare's static assets do (wrangler.jsonc):
// _redirects' static rules first, a directory as its index.html, "/x" as
// x.html when that exists, "/x" redirected to "/x/" when x/index.html
// exists, and 404.html with a 404 for what is missing. No dependencies.
// A site whose Worker runs code in front of its assets names a module of
// routes, its local stand-in: `answer(path, request, response)` answers a
// request and returns true, or returns false and leaves it to the assets
// (tinyactors.dev's presence/routes.mjs).
//
//   node kit/tools/serve.mjs build/site 4321 [routes.mjs]

import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { ranged } from './range.mjs';
import { pathToFileURL } from 'node:url';
import { extname, join, normalize, resolve } from 'node:path';

const [root = 'build/site', port = '4321', routes] = process.argv.slice(2);
const local = routes ? await import(pathToFileURL(resolve(routes)).href) : null;

const types = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.json': 'application/json',
  '.wasm': 'application/wasm',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.ico': 'image/x-icon',
  '.woff2': 'font/woff2',
  '.xml': 'application/xml; charset=utf-8',
  '.xsd': 'application/xml; charset=utf-8',
  '.txt': 'text/plain; charset=utf-8',
  '.mp4': 'video/mp4',
  '.webm': 'video/webm',
  '.jpg': 'image/jpeg',
};

// _redirects: "from to status", one a line, every rule static here.
const redirects = new Map(
  (await readFile(join(root, '_redirects'), 'utf8').catch(() => ''))
    .split('\n')
    .map((line) => line.trim().split(/\s+/))
    .filter((rule) => rule.length >= 2 && rule[0].startsWith('/'))
    .map(([from, to, status = '302']) => [from, { to, status: Number(status) }]),
);

const isFile = async (path) => (await stat(path).catch(() => null))?.isFile() ?? false;

createServer(async (request, response) => {
  const path = normalize(decodeURIComponent(new URL(request.url, 'http://localhost').pathname));
  if (local && (await local.answer(path, request, response))) return;
  if (path.includes('..')) {
    response.writeHead(400).end();
    return;
  }
  const redirect = redirects.get(path);
  if (redirect) return response.writeHead(redirect.status, { location: redirect.to }).end();
  let file = join(root, path.endsWith('/') ? join(path, 'index.html') : path);
  if (!path.endsWith('/') && !(await isFile(file)) && (await isFile(`${file}.html`))) file = `${file}.html`;
  let status = 200;
  if (!path.endsWith('/') && (await isFile(join(root, path, 'index.html')))) {
    response.writeHead(307, { location: `${path}/` }).end();
    return;
  }
  if (!(await isFile(file))) {
    file = join(root, '404.html');
    status = 404;
  }
  const type = types[extname(file)] ?? 'application/octet-stream';
  if (status === 404) return response.writeHead(404, { 'content-type': type }).end(await readFile(file));
  const part = ranged(await readFile(file), request.headers.range);
  response.writeHead(part.status, { 'content-type': type, ...part.headers });
  response.end(part.body ?? undefined);
}).listen(Number(port), () => console.log(`site: http://localhost:${port}/ serves ${root}`));
