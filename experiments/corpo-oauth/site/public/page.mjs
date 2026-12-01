// What every page of the public verifier host shares: the test-deployment
// notice, the shell, the security headers. The host is public
// (https://ta-oauth-public.exe.xyz): every page it serves says, before
// anything else, that it is a test deployment with fixture sign-in and test
// data only.
import {createHash} from 'node:crypto';

export const escape = text => String(text ?? '').replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;').replaceAll("'", '&#39;');

export const NOTICE_TEXT = 'Test deployment of an OAuth conformance verifier. Fixture sign-in only (test users Alice and Bob, no password); no real accounts; test data only. Do not enter real credentials or data here.';

// The notice as HTML with no style attribute and no script, so a page whose
// Content-Security-Policy forbids inline styles (the provider's) still shows it.
export const NOTICE_HTML = `<p role="note" data-test-deployment="true"><strong>Test deployment.</strong> ${escape(NOTICE_TEXT.replace(/^Test deployment of an /, 'An '))}</p>`;

const STYLE = `:root{color-scheme:light dark;--bg:#f6f7f9;--fg:#1b2028;--muted:#5d6876;--line:#d5dbe3;--card:#fff;--accent:#2b6fd6;--warn:#7a4f00;--warn-bg:#fff1cc;--ok:#1a7f37;--bad:#cf222e}
@media (prefers-color-scheme:dark){:root{--bg:#101317;--fg:#e5e9ed;--muted:#97a2ae;--line:#2a3038;--card:#181d23;--accent:#79aef7;--warn:#ecc569;--warn-bg:#2c2414;--ok:#56d364;--bad:#ff7b72}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.55 system-ui,sans-serif}
main{max-width:760px;margin:0 auto;padding:24px 16px 64px}h1{font-size:1.6rem;line-height:1.25;margin:.4em 0}h2{font-size:1.15rem;margin:1.6em 0 .4em}
.notice{background:var(--warn-bg);color:var(--warn);border-radius:8px;padding:12px 16px;font-size:15px}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:16px 20px;margin:12px 0}
code{font-size:.9em;overflow-wrap:anywhere}a{color:var(--accent)}small,.muted{color:var(--muted)}
button{font:inherit;padding:10px 16px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--fg);cursor:pointer;margin:4px 8px 4px 0}button:hover{border-color:var(--accent)}
button.primary{background:var(--accent);border-color:var(--accent);color:#fff}
table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid var(--line);padding:4px 8px;text-align:left;vertical-align:top;overflow-wrap:anywhere}
.ok{color:var(--ok)}.bad{color:var(--bad)}textarea,input[type=text]{font:inherit;width:100%;padding:8px;border-radius:6px;border:1px solid var(--line);background:var(--bg);color:var(--fg)}
ol li,ul li{margin:.3em 0}`;

export function shell(title, body, {script = ''} = {}) {
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><meta name="robots" content="noindex"><title>${escape(title)}</title><style>${STYLE}</style></head><body><main>
<p class="notice" role="note" data-test-deployment="true"><strong>Test deployment.</strong> ${escape(NOTICE_TEXT.replace(/^Test deployment of an /, 'An '))}</p>
${body}</main>${script ? `<script>${script}</script>` : ''}</body></html>`;
}

// Headers for a page of ours: no framing, no referrer (an operator page's URL
// holds its token), nothing cached. A page with a script passes its hash.
export function pageHeaders({scriptHash = null, formAction = "'self'"} = {}) {
  return {
    'content-type': 'text/html; charset=utf-8',
    'content-security-policy': `default-src 'none'; style-src 'unsafe-inline'; img-src 'self'; connect-src 'self'; form-action ${formAction}; frame-ancestors 'none'; base-uri 'none'${scriptHash ? `; script-src '${scriptHash}'` : ''}`,
    'x-content-type-options': 'nosniff',
    'x-frame-options': 'DENY',
    'referrer-policy': 'no-referrer',
    'cache-control': 'no-store',
    'x-robots-tag': 'noindex',
  };
}

export function sendPage(res, status, title, body, {script = '', formAction = "'self'"} = {}) {
  let scriptHash = null;
  if (script) scriptHash = 'sha256-' + createHashSync(script);
  res.writeHead(status, pageHeaders({scriptHash, formAction}));
  res.end(shell(title, body, {script}));
}

function createHashSync(text) { return createHash('sha256').update(text).digest('base64'); }

export function sendJSON(res, status, value, headers = {}) {
  res.writeHead(status, {'content-type': 'application/json', 'cache-control': 'no-store', 'x-content-type-options': 'nosniff', ...headers});
  res.end(JSON.stringify(value));
}

export async function readBody(req, limit = 65536) {
  const chunks = [];
  let size = 0;
  for await (const chunk of req) {
    size += chunk.length;
    if (size > limit) throw Object.assign(Error('body too large'), {status: 413});
    chunks.push(chunk);
  }
  return Buffer.concat(chunks);
}
