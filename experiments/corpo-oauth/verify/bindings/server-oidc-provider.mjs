// Bindings for oidc-provider (panva, npm) as a verifier target, written
// against verify/contracts/processors.xsd only. The sign-in binding drives
// oidc-provider's development interactions: its login form (any login, with
// the descriptor's account), then its consent form (prompt=consent; or its
// abort link to refuse). It is a user agent: it follows the target's own redirects and keeps
// its cookies, and returns the navigation that leaves the target.
import {firstForm, page} from './server-corpo.mjs';

const MAX_STEPS = 14;

function cookieJar() {
  const cookies = new Map();
  return {
    take(lines) {
      for (const line of lines) {
        const [pair, ...attributes] = line.split(';');
        const at = pair.indexOf('=');
        const name = pair.slice(0, at).trim(), value = pair.slice(at + 1).trim();
        const expired = attributes.some(attribute => /^\s*expires\s*=\s*thu, 01 jan 1970/i.test(attribute) || /^\s*max-age\s*=\s*0\s*$/i.test(attribute));
        if (expired || value === '') cookies.delete(name); else cookies.set(name, value);
      }
    },
    header() { return [...cookies].map(([name, value]) => name + '=' + value).join('; '); },
  };
}

export function signInBinding({target, network}) {
  const origin = new URL(target.issuer).origin;
  const account = target.accounts[0] || {login: 'verifier', password: 'verifier'};
  return {
    async perform(event, data) {
      const label = data.label === undefined ? {} : {label: data.label};
      const jar = cookieJar(), pages = [];
      let request = {url: data.url, method: 'GET'}, consented = false;
      for (let step = 0; step < MAX_STEPS; step++) {
        const cookie = jar.header();
        const [kind, response] = await network.request({...request, headers: {...(cookie ? {cookie} : {}), accept: 'text/html'}});
        if (kind !== 'http.response') return ['sign-in.failed', {...label, reason: 'no response: ' + response.error, url: request.url}];
        jar.take(response.cookies);
        pages.push(page(request.url, response));
        const location = response.headers.location;
        if ([301, 302, 303, 307, 308].includes(response.status) && location) {
          const next = new URL(location, request.url);
          if (next.origin !== origin) {
            if (data.consent === 'deny' && !consented) return ['sign-in.failed', {...label, reason: 'the target did not ask for consent, so it could not be refused', url: request.url}];
            return ['sign-in.navigated', {...label, url: next.href, method: 'GET', pages}];
          }
          request = {url: next.href, method: 'GET'};
          continue;
        }
        if (response.status !== 200) return ['sign-in.failed', {...label, reason: 'the target answered ' + response.status, url: request.url, status: response.status}];
        const html = response.body;
        const form = firstForm(html);
        if (form && 'login' in form.fields) {
          request = {url: new URL(form.action, request.url).href, method: 'POST', form: {...form.fields, login: account.login, password: account.password || 'verifier'}};
          continue;
        }
        if (form && (form.fields.prompt === 'consent' || /\/confirm$/.test(new URL(form.action, request.url).pathname))) {
          consented = true;
          if (data.consent === 'approve') { request = {url: new URL(form.action, request.url).href, method: 'POST', form: form.fields}; continue; }
          const abort = /<a href="([^"]*\/abort)"/.exec(html);
          if (!abort) return ['sign-in.failed', {...label, reason: 'no way to refuse consent on the page', url: request.url, status: 200}];
          request = {url: new URL(abort[1].replaceAll('&amp;', '&'), request.url).href, method: 'GET'};
          continue;
        }
        if (form && form.method === 'POST') {
          const action = new URL(form.action, request.url);
          if (action.origin !== origin) return ['sign-in.navigated', {...label, url: action.href, method: 'POST', form: form.fields, pages}];
        }
        return ['sign-in.failed', {...label, reason: 'a page the binding does not know', url: request.url, status: 200}];
      }
      return ['sign-in.failed', {...label, reason: 'too many steps', url: request.url}];
    },
  };
}

// oidc-provider registers clients dynamically and lets an authenticated
// client introspect its own tokens: nothing to provision out of band.
export function provisioningBinding() {
  return {
    async perform(event, data) {
      const label = data.label === undefined ? {} : {label: data.label};
      if (event === 'provisioning.client') return ['provisioning.refused', {...label, reason: 'this target registers clients dynamically'}];
      if (event === 'provisioning.permit') return ['provisioning.permitted', {...label, client_id: data.client_id, permission: data.permission, granted: true}];
      throw Error('provisioning: unknown request ' + event);
    },
  };
}

export function createBinding(name, context) {
  if (name === 'sign-in') return signInBinding(context);
  if (name === 'provisioning') return provisioningBinding();
  throw Error('server-oidc-provider: no binding ' + name);
}
