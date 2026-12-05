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

import { createHash } from 'node:crypto';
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

// _headers: Cloudflare static-asset header rules (exact path or prefix/*).
const headerRules = [];
{
  let current = null;
  for (const line of (await readFile(join(root, '_headers'), 'utf8').catch(() => '')).split('\n')) {
    if (!line.trim() || line.trim().startsWith('#')) continue;
    if (!/^\s/.test(line)) {
      current = { pattern: line.trim(), headers: [] };
      headerRules.push(current);
    } else if (current) {
      const colon = line.indexOf(':');
      if (colon > 0) current.headers.push([line.slice(0, colon).trim().toLowerCase(), line.slice(colon + 1).trim()]);
    }
  }
}

function matchedHeaders(path) {
  const out = {};
  for (const { pattern, headers } of headerRules) {
    const match = pattern.endsWith('/*')
      ? path.startsWith(pattern.slice(0, -1))
      : pattern.startsWith('/*.')
        ? path.endsWith(pattern.slice(2))
        : path === pattern;
    if (match) for (const [name, value] of headers) out[name] = value;
  }
  return out;
}

function etagMatches(ifNoneMatch, etag) {
  if (!ifNoneMatch) return false;
  const strip = (tag) => tag.trim().replace(/^W\//, '');
  const target = strip(etag);
  return ifNoneMatch.split(',').some((candidate) => candidate.trim() === '*' || strip(candidate) === target);
}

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
  const body = await readFile(file);
  if (status === 404) return response.writeHead(404, { 'content-type': type }).end(body);
  const etag = `"${createHash('sha256').update(body).digest('hex').slice(0, 32)}"`;
  const extra = matchedHeaders(path);
  const baseHeaders = {
    'content-type': type,
    'cache-control': 'public, max-age=0, must-revalidate',
    ...extra,
    etag,
  };
  if (etagMatches(request.headers['if-none-match'], etag)) {
    response.writeHead(304, baseHeaders).end();
    return;
  }
  const part = ranged(body, request.headers.range);
  response.writeHead(part.status, { ...baseHeaders, ...part.headers });
  response.end(request.method === 'HEAD' ? undefined : (part.body ?? undefined));
}).listen(Number(port), () => console.log(`site: http://localhost:${port}/ serves ${root}`));
