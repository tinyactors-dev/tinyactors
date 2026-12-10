import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DS_ROOT = path.resolve(__dirname, '..');
const REPO = path.resolve(DS_ROOT, '../../..');
const TS_BRAND = path.join(REPO, 'website/sites/tinyscript/brand');
const KIT_ICONS = path.join(REPO, 'website/kit/icons/platforms');
const WEB_ANT = path.join(REPO, 'website/.agents/skills/ant-animation/scripts');
const WEB_MOTION = path.join(REPO, 'website/demos/homepage-motion');

function parsePort(argv) {
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === '--port' && argv[i + 1]) return Number(argv[i + 1]);
    if (arg.startsWith('--port=')) return Number(arg.slice(7));
  }
  return Number(process.env.PORT || 4173);
}

const PORT = parsePort(process.argv.slice(2));

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.jsx': 'text/plain; charset=utf-8',
  '.ts': 'text/plain; charset=utf-8',
  '.md': 'text/plain; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.webp': 'image/webp',
  '.woff2': 'font/woff2',
  '.ico': 'image/x-icon',
  '.webmanifest': 'application/manifest+json',
};

const THEME_SYNC_SNIPPET = `
<script>
(function(){
  const apply = (theme) => {
    if (theme === 'dark') document.documentElement.setAttribute('data-theme', 'dark');
    else document.documentElement.removeAttribute('data-theme');
  };
  const params = new URLSearchParams(location.search);
  if (params.get('theme')) apply(params.get('theme'));
  window.addEventListener('message', (e) => {
    if (e.data && e.data.type === 'ta-theme') apply(e.data.theme);
  });
})();
</script>
`;

function parseCardMeta(filePath, relURL) {
  const raw = fs.readFileSync(filePath, 'utf8');
  const firstLine = raw.split(/\r?\n/, 1)[0] || '';
  const m = firstLine.match(/<!--\s*@dsCard\s+(.+?)\s*-->/);
  const attrs = {};
  if (m) {
    for (const pair of m[1].matchAll(/(\w+)="([^"]*)"/g)) {
      attrs[pair[1]] = pair[2].replace(/&quot;/g, '"').replace(/&amp;/g, '&');
    }
  }
  const vp = (attrs.viewport || '760x360').split('x').map(Number);
  return {
    id: relURL.replace(/[^a-z0-9]+/gi, '-').replace(/^-|-$/g, '').toLowerCase(),
    name: attrs.name || path.basename(filePath, '.html'),
    subtitle: attrs.subtitle || '',
    group: attrs.group || 'Other',
    width: vp[0] || 760,
    height: vp[1] || 360,
    url: '/ds/' + relURL,
    relPath: '.agents/skills/tinyactors-design/' + relURL,
  };
}

function parseTokensCSS() {
  const files = ['colors', 'typography', 'spacing', 'effects'];
  const out = {};
  for (const f of files) {
    const css = fs.readFileSync(path.join(DS_ROOT, 'tokens', `${f}.css`), 'utf8');
    const blocks = { light: [], dark: [] };
    for (const m of css.matchAll(/(:root|\[data-theme="dark"\])\s*\{([\s\S]*?)\}/g)) {
      const theme = m[1] === ':root' ? 'light' : 'dark';
      const body = m[2].replace(/\/\*[\s\S]*?\*\//g, '');
      for (const decl of body.split(';')) {
        const idx = decl.indexOf(':');
        if (idx === -1) continue;
        const name = decl.slice(0, idx).trim();
        const value = decl.slice(idx + 1).trim();
        if (name.startsWith('--')) blocks[theme].push({ name, value });
      }
    }
    out[f] = blocks;
  }
  return out;
}

function buildCatalog() {
  const guidelinesDir = path.join(DS_ROOT, 'guidelines');
  const guidelines = fs.readdirSync(guidelinesDir)
    .filter((f) => f.endsWith('.html'))
    .sort()
    .map((f) => parseCardMeta(path.join(guidelinesDir, f), `guidelines/${f}`));

  const compDir = path.join(DS_ROOT, 'components');
  const componentCards = [];
  for (const cat of fs.readdirSync(compDir).sort()) {
    const full = path.join(compDir, cat);
    if (!fs.statSync(full).isDirectory()) continue;
    const files = fs.readdirSync(full).sort();
    const prompts = {};
    const dts = {};
    for (const f of files) {
      if (f.endsWith('.prompt.md')) {
        prompts[f.replace('.prompt.md', '')] = fs.readFileSync(path.join(full, f), 'utf8');
      } else if (f.endsWith('.d.ts')) {
        dts[f.replace('.d.ts', '')] = fs.readFileSync(path.join(full, f), 'utf8');
      }
    }
    for (const f of files) {
      if (!f.endsWith('.card.html')) continue;
      const card = parseCardMeta(path.join(full, f), `components/${cat}/${f}`);
      card.category = cat;
      card.isDepth = f.includes('depth');
      card.prompts = prompts;
      card.dts = dts;
      componentCards.push(card);
    }
  }

  return {
    generatedAt: new Date().toISOString(),
    guidelines,
    componentCards,
    tokens: parseTokensCSS(),
    explorations: [
      {
        id: 'depth-sketches',
        name: 'Depth Sketches (12 interactive studies)',
        subtitle: 'Vellum overlays, registration offsets, paper levels, memory hierarchy, DoF, lift, exploded axonometric, mailbox stack, tilted PCB, orbitable struct, parallax, C4 dive.',
        url: '/ds/explorations/Depth%20Sketches.html',
        relPath: '.agents/skills/tinyactors-design/explorations/Depth Sketches.html',
      },
      {
        id: 'memory-sketches',
        name: 'Memory Sketches',
        subtitle: 'Byte-level struct layouts, cache lines, ring buffers, and quantity bars.',
        url: '/ds/explorations/Memory%20Sketches.html',
        relPath: '.agents/skills/tinyactors-design/explorations/Memory Sketches.html',
      },
    ],
    uiKits: [
      {
        id: 'kit-website',
        name: 'Website UI Kit (prototype)',
        subtitle: 'Landing + three-column docs prototype built on the React prototyping bundle.',
        url: '/ds/ui_kits/website/index.html',
        relPath: '.agents/skills/tinyactors-design/ui_kits/website/index.html',
      },
      {
        id: 'kit-inspector',
        name: 'Inspector UI Kit (prototype)',
        subtitle: 'Three-pane actor devtool: supervision tree, statechart sheet, event log / state / mailbox.',
        url: '/ds/ui_kits/inspector/index.html',
        relPath: '.agents/skills/tinyactors-design/ui_kits/inspector/index.html',
      },
    ],
  };
}

function safeResolve(base, subPath) {
  const decoded = decodeURIComponent(subPath);
  const full = path.resolve(base, '.' + (decoded.startsWith('/') ? decoded : '/' + decoded));
  if (!full.startsWith(base)) return null;
  return full;
}

function serveFile(res, filePath, injectThemeSync = false) {
  if (!filePath || !fs.existsSync(filePath) || fs.statSync(filePath).isDirectory()) {
    res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('Not found');
    return;
  }
  const ext = path.extname(filePath).toLowerCase();
  const mime = MIME[ext] || 'application/octet-stream';
  if (injectThemeSync && ext === '.html') {
    let html = fs.readFileSync(filePath, 'utf8');
    if (html.includes('</body>')) {
      html = html.replace('</body>', `${THEME_SYNC_SNIPPET}</body>`);
    } else {
      html += THEME_SYNC_SNIPPET;
    }
    res.writeHead(200, { 'Content-Type': mime, 'Cache-Control': 'no-cache' });
    res.end(html);
    return;
  }
  res.writeHead(200, { 'Content-Type': mime, 'Cache-Control': 'no-cache' });
  fs.createReadStream(filePath).pipe(res);
}

const server = http.createServer((req, res) => {
  const url = new URL(req.url, `http://${req.headers.host || 'localhost'}`);
  const p = url.pathname;

  if (p === '/api/catalog.json') {
    const body = JSON.stringify(buildCatalog());
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-cache' });
    res.end(body);
    return;
  }

  if (p.startsWith('/ds/')) {
    const full = safeResolve(DS_ROOT, p.slice(3));
    return serveFile(res, full, true);
  }
  if (p.startsWith('/brand-ts/')) {
    const full = safeResolve(TS_BRAND, p.slice(9));
    return serveFile(res, full, false);
  }
  if (p.startsWith('/kit-icons/')) {
    const full = safeResolve(KIT_ICONS, p.slice(10));
    return serveFile(res, full, false);
  }
  if (p.startsWith('/web-ant/')) {
    const full = safeResolve(WEB_ANT, p.slice(8));
    return serveFile(res, full, false);
  }
  if (p.startsWith('/web-motion/')) {
    const full = safeResolve(WEB_MOTION, p.slice(11));
    return serveFile(res, full, false);
  }

  if (p === '/' || p === '/index.html') {
    return serveFile(res, path.join(__dirname, 'index.html'), false);
  }
  const local = safeResolve(__dirname, p);
  return serveFile(res, local, false);
});

server.listen(PORT, '0.0.0.0', () => {
  console.log(`Tinyactors Design System Showcase listening on http://0.0.0.0:${PORT}`);
});
