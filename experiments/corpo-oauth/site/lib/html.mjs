// HTML helpers: escaping, the page shell, small shared pieces.
export const escape = value => String(value ?? '').replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;').replaceAll("'", '&#39;');

// A tagged template whose interpolations are escaped unless wrapped in raw().
class Raw { constructor(text) { this.text = text; } toString() { return this.text; } }
export const raw = text => new Raw(String(text));
export function html(strings, ...values) {
  let out = strings[0];
  values.forEach((value, index) => {
    const text = Array.isArray(value) ? value.map(item => item instanceof Raw ? item.text : escape(item)).join('') : value instanceof Raw ? value.text : escape(value);
    out += text + strings[index + 1];
  });
  return raw(out);
}

const NAV = [
  ['/', 'Home'], ['/lab/', 'Lab'], ['/claims/', 'Claims'], ['/charts/', 'Charts'], ['/stages/', 'Tests'], ['/verify/', 'Verifier'], ['/provider/', 'Provider'],
];

export function page({title, path, body, description = '', scripts = []}) {
  const current = href => href === '/' ? path === '/' : path.startsWith(href);
  return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${escape(title)} · OAuth lab</title>
${description ? `<meta name="description" content="${escape(description)}">` : ''}
<meta name="referrer" content="no-referrer">
<link rel="icon" href="/static/icon.svg" type="image/svg+xml">
<link rel="stylesheet" href="/static/site.css">
<script src="/static/site.js" type="module"></script>
${scripts.map(src => `<script src="${escape(src)}" type="module"></script>`).join('\n')}
</head>
<body>
<header class="top"><div class="top-inner">
<a class="brand" href="/"><span class="brand-mark" aria-hidden="true">◈</span><span>OAuth lab <small>statecharts on tinyactors</small></span></a>
<nav class="nav" aria-label="Sections">${NAV.map(([href, label]) => `<a href="${href}"${current(href) ? ' aria-current="page"' : ''}>${label}</a>`).join('')}</nav>
<button class="theme" id="theme" type="button">Theme</button>
</div></header>
<main>
${body}
</main>
<footer class="foot"><span>An experiment of the tinyactors repository: experiments/corpo-oauth. A test deployment, private to its owner.</span><span><a href="/about/">How this site is built</a></span></footer>
</body>
</html>
`;
}

export const pill = (status, label = status) => html`<span class="pill s-${status}">${label}</span>`;

export function bar(parts, total) {
  if (!total) return raw('<div class="bar"></div>');
  return raw(`<div class="bar" role="img" aria-label="${escape(parts.map(([kind, count]) => count + ' ' + kind).join(', '))}">${parts.map(([kind, count]) => count ? `<span class="${kind}" style="width:${(100 * count / total).toFixed(2)}%"></span>` : '').join('')}</div>`);
}

export const number = value => Number(value).toLocaleString('en-US');

// XML source with line numbers and light highlighting.
export function source(text) {
  const lines = escape(text).split('\n').map(line => line
    .replace(/(&lt;!--.*?--&gt;)/g, '<span class="cmt">$1</span>')
    .replace(/(&lt;\/?)([A-Za-z][\w:.-]*)/g, '$1<span class="tag">$2</span>')
    .replace(/(\s)([\w:.-]+)=(&quot;)/g, '$1<span class="att">$2</span>=$3'));
  return raw(`<pre class="source"><code>${lines.map(line => `<span class="l">${line || ' '}</span>`).join('')}</code></pre>`);
}
