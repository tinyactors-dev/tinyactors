// Bindings for this project's server (server.mjs) as a verifier target,
// written against verify/contracts/processors.xsd only. The sign-in binding is
// a user agent at the target's pages: it follows the target's own redirects
// (the local Google fixture sign-in), keeps the target's cookies, and approves
// or denies at the consent form; it returns the navigation that leaves the
// target. It reaches the target only through the run's network (verify/probes.mjs).

const MAX_STEPS = 12;

function cookieJar() {
  const cookies = new Map();
  return {
    take(setCookies) {
      for (const line of setCookies) {
        const [pair, ...attributes] = line.split(';');
        const at = pair.indexOf('=');
        const name = pair.slice(0, at).trim(), value = pair.slice(at + 1).trim();
        const expired = attributes.some(attribute => /^\s*max-age\s*=\s*0\s*$/i.test(attribute));
        if (expired || value === '') cookies.delete(name); else cookies.set(name, value);
      }
    },
    header() { return [...cookies].map(([name, value]) => name + '=' + value).join('; '); },
  };
}

const SECURITY_HEADERS = ['x-frame-options', 'content-security-policy', 'cache-control', 'strict-transport-security', 'referrer-policy'];

// A page the user agent saw at the target, as the sign-in contract reports it.
export function page(url, response) {
  const headers = {};
  for (const name of SECURITY_HEADERS) if (response.headers[name] !== undefined) headers[name] = response.headers[name];
  return {url, status: response.status, cookies: response.cookies, headers};
}

const unescapeHTML = text => text.replaceAll('&quot;', '"').replaceAll('&#39;', "'").replaceAll('&lt;', '<').replaceAll('&gt;', '>').replaceAll('&amp;', '&');

// Hidden inputs of the first form on a page, and its action and method.
export function firstForm(html) {
  const form = /<form\b([^>]*)>([\s\S]*?)<\/form>/i.exec(html);
  if (!form) return null;
  const attribute = (text, name) => { const match = new RegExp('\\b' + name + '\\s*=\\s*"([^"]*)"', 'i').exec(text); return match ? unescapeHTML(match[1]) : undefined; };
  const fields = {};
  for (const input of form[2].matchAll(/<input\b([^>]*)>/gi)) {
    const name = attribute(input[1], 'name');
    if (name !== undefined) fields[name] = attribute(input[1], 'value') ?? '';
  }
  return {action: attribute(form[1], 'action') || '', method: (attribute(form[1], 'method') || 'get').toUpperCase(), fields};
}

export function signInBinding({target, network}) {
  const origin = new URL(target.issuer).origin;
  return {
    async perform(event, data) {
      const label = data.label === undefined ? {} : {label: data.label};
      const jar = cookieJar(), pages = [];
      let request = {url: data.url, method: 'GET'}, consented = false;
      for (let step = 0; step < MAX_STEPS; step++) {
        const cookie = jar.header();
        const [kind, response] = await network.request({...request, headers: {...(request.headers || {}), ...(cookie ? {cookie} : {}), accept: 'text/html'}});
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
        // The manual continuation page of an authorization error (a link the
        // user follows back to the client).
        const link = /<a rel="noreferrer" href="([^"]+)"/.exec(html);
        const form = firstForm(html);
        if (form && form.fields.flow !== undefined && form.fields.csrf !== undefined) {
          const action = new URL(form.action || '/consent', request.url).href;
          request = {url: action, method: 'POST', form: {flow: form.fields.flow, csrf: form.fields.csrf, approve: data.consent === 'approve' ? 'yes' : 'no'}};
          consented = true;
          continue;
        }
        if (form && form.method === 'POST') {
          const action = new URL(form.action, request.url);
          if (action.origin !== origin) return ['sign-in.navigated', {...label, url: action.href, method: 'POST', form: form.fields, pages}];
        }
        // A web_message response: the page posts the response to its opener
        // at the origin it names (RFC 9700 4.16).
        const message = /<script type="application\/json" id="authorization-response" data-target-origin="([^"]*)">([\s\S]*?)<\/script>/.exec(html);
        if (message) {
          let fields = {};
          try { fields = JSON.parse(message[2].replaceAll('\\u003c', '<')).response || {}; } catch { /* not the response */ }
          const form = Object.fromEntries(Object.entries(fields).map(([name, value]) => [name, String(value)]));
          if (data.consent === 'deny' && !consented) return ['sign-in.failed', {...label, reason: 'the target did not ask for consent, so it could not be refused', url: request.url}];
          return ['sign-in.navigated', {...label, url: unescapeHTML(message[1]) || '*', method: 'MESSAGE', form, pages}];
        }
        if (link) return ['sign-in.navigated', {...label, url: new URL(unescapeHTML(link[1]), request.url).href, method: 'GET', pages}];
        return ['sign-in.failed', {...label, reason: 'a page the binding does not know', url: request.url, status: 200}];
      }
      return ['sign-in.failed', {...label, reason: 'too many steps', url: request.url}];
    },
  };
}

// Provisioning: the server registers clients dynamically, so the verifier
// registers its own; a permission the operator grants out of band (calling
// the introspection endpoint) needs the operator's hand, given as
// permit(clientId, permission) by whoever runs the deployment.
export function provisioningBinding({permit, softwareStatement} = {}) {
  return {
    async perform(event, data) {
      const label = data.label === undefined ? {} : {label: data.label};
      if (event === 'provisioning.client') return ['provisioning.refused', {...label, reason: 'this target registers clients dynamically'}];
      if (event === 'provisioning.software-statement') {
        if (!softwareStatement) return ['provisioning.refused', {...label, reason: 'no software publisher the target trusts signs for the verifier'}];
        return ['provisioning.software-statement.ok', {...label, software_statement: await softwareStatement(data.claims)}];
      }
      if (event === 'provisioning.permit') {
        if (!permit) return ['provisioning.refused', {...label, reason: 'no operator access to grant ' + data.permission}];
        await permit(data.client_id, data.permission);
        return ['provisioning.permitted', {...label, client_id: data.client_id, permission: data.permission, granted: true}];
      }
      throw Error('provisioning: unknown request ' + event);
    },
  };
}

export function createBinding(name, context) {
  if (name === 'sign-in') return signInBinding(context);
  if (name === 'provisioning') return provisioningBinding({});
  throw Error('server-corpo: no binding ' + name);
}
