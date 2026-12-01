// Where an HTTP authorization reply sends the browser: a 302's Location, or
// the continuation link of the manual error page the provider renders when it
// must not redirect automatically (an unauthenticated error, RFC 9700 4.11).
const pages = new WeakMap();
const unescape = text => text.replaceAll('&quot;', '"').replaceAll('&#39;', "'").replaceAll('&lt;', '<').replaceAll('&amp;', '&');

export async function navigationTarget(response) {
  const location = response.headers.get('location');
  if (location) return new URL(location);
  if (!pages.has(response)) pages.set(response, response.text());
  const link = (await pages.get(response)).match(/<a rel="noreferrer" href="([^"]+)"/);
  if (!link) throw Error('Not an authorization navigation (status ' + response.status + ')');
  return new URL(unescape(link[1]));
}

export async function isNavigation(response) {
  if (response.status === 302) return true;
  if (response.status !== 200) return false;
  try { await navigationTarget(response); return true; } catch { return false; }
}
