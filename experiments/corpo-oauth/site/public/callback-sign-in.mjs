// The sign-in binding of a signed-in pilot (urn:verify:sign-in,
// verify/contracts/processors.xsd), for a target the verifier holds no account
// at: a person signs in at the target in their own browser, and the target's
// redirect comes back to this public host's redirect URI. Nothing else in the
// contract changes, so the server charts (verify/charts/server-*.scxml) run
// unchanged against a target where a person signs in.
//
//   sign-in.authorize {url, consent}  queues the authorization request for the person;
//   the redirect to /pilot/<client>/callback with that request's state
//                                     answers sign-in.navigated {url: the callback URL, method GET, pages: []};
//   the person reporting an error page, or no redirect in timeoutMs,
//                                     answers sign-in.failed.
//
// The person keeps one page open, the run's operator page
// (/pilot/run/<token>, the token unguessable and shown only to whoever starts
// the run). It shows the request waiting and, when "open each sign-in" is on,
// navigates the tab to it; the target's redirect to the callback is sent back
// to the operator page, so a target that remembers the person's sign-in and
// consent takes the tab through every request of the run by itself.
//
// The binding never sees the person's credentials or the target's pages: only
// the URL the browser is sent back to. That URL holds an authorization code,
// which lives in this process's memory only (it goes to the chart that asked)
// and is never logged.
import http from 'node:http';
import {randomBytes, timingSafeEqual} from 'node:crypto';
import {escape, sendPage, sendJSON, readBody} from './page.mjs';

export function callbackSignIn({origin, client, port = 18500, timeoutMs = 15 * 60 * 1000, title = 'Signed-in pilot', target = ''}) {
  const token = randomBytes(24).toString('base64url');
  const operatorPath = '/pilot/run/' + token;
  const callbackPath = '/pilot/' + client + '/callback';
  const queue = [];          // waiting requests: {id, url, state, consent, since, settle}
  const history = [];        // finished: {id, outcome, at, detail} (no URLs: they may hold codes)
  let counter = 0, finished = null, server = null;
  const listeners = new Set();

  const settle = (entry, reply, outcome, detail) => {
    if (entry.done) return;
    entry.done = true;
    clearTimeout(entry.timer);
    queue.splice(queue.indexOf(entry), 1);
    history.push({id: entry.id, outcome, at: new Date().toISOString(), detail: detail || ''});
    entry.settle(reply);
    for (const listener of listeners) listener();
  };

  const binding = {
    async perform(event, data) {
      if (event !== 'sign-in.authorize') throw Error('sign-in: unknown request ' + event);
      const label = data.label === undefined ? {} : {label: data.label};
      if (finished) return ['sign-in.failed', {...label, reason: 'the run is ending', url: callbackPath}];
      let state = null;
      try { state = new URL(data.url).searchParams.get('state'); } catch { /* the chart's URL */ }
      return new Promise(resolve => {
        const entry = {id: ++counter, url: data.url, state, consent: data.consent || 'approve', since: Date.now(), settle: resolve, label};
        entry.timer = setTimeout(() => settle(entry, ['sign-in.failed', {...label, reason: `the person did not complete the sign-in in ${Math.round(timeoutMs / 60000)} minutes`, url: callbackPath}], 'timed out'), timeoutMs);
        queue.push(entry);
        for (const listener of listeners) listener();
      });
    },
  };

  const tokenMatches = candidate => {
    const a = Buffer.from(String(candidate)), b = Buffer.from(token);
    return a.length === b.length && timingSafeEqual(a, b);
  };

  function status() {
    const current = queue[0];
    return {
      title, target, finished,
      current: current ? {id: current.id, url: current.url, consent: current.consent, waitingSeconds: Math.round((Date.now() - current.since) / 1000)} : null,
      waiting: queue.length,
      history,
    };
  }

  const SCRIPT = `(()=>{const base=location.pathname.replace(/\\/$/,'');let opened=+sessionStorage.getItem('opened')||0;
const auto=document.getElementById('auto');auto.checked=sessionStorage.getItem('auto')!=='0';auto.onchange=()=>sessionStorage.setItem('auto',auto.checked?'1':'0');
const show=s=>{const c=document.getElementById('current');const h=document.getElementById('history');
if(s.finished){c.innerHTML='';c.append(Object.assign(document.createElement('p'),{textContent:'The run has finished: '+s.finished+'. You can close this tab.'}));}
else if(s.current){c.innerHTML='';const p=document.createElement('p');p.textContent='Sign-in '+s.current.id+' is waiting ('+s.current.waitingSeconds+' s). '+(s.current.consent==='deny'?'At the consent step, DENY this one.':'Sign in and approve.');
const a=document.createElement('a');a.href=s.current.url;a.textContent='Open sign-in '+s.current.id;a.rel='noreferrer';c.append(p,a);
document.getElementById('failed-id').value=s.current.id;document.getElementById('failed').hidden=false;document.getElementById('returned-id').value=s.current.id;document.getElementById('returned').hidden=false;
if(auto.checked&&opened<s.current.id){opened=s.current.id;sessionStorage.setItem('opened',String(opened));location.href=s.current.url;}}
else{c.textContent='Nothing to sign in to right now; the verifier is working. This page updates by itself.';document.getElementById('failed').hidden=true;document.getElementById('returned').hidden=true;}
h.textContent=s.history.map(e=>'#'+e.id+' '+e.outcome+(e.detail?' ('+e.detail+')':'')).join('\\n');};
const poll=()=>fetch(base+'/status',{cache:'no-store'}).then(r=>r.json()).then(s=>{show(s);if(!s.finished)setTimeout(poll,1500);}).catch(()=>setTimeout(poll,3000));poll();})();`;

  function operatorPage(res) {
    sendPage(res, 200, title, `<h1>${escape(title)}</h1>
<p>You sign in at <strong>${escape(target)}</strong> with your own account, in this browser. The verifier never sees your credentials or the pages there: only the address the provider sends this tab back to.</p>
<div class="card" aria-live="polite"><div id="current">Loading…</div>
<p><label><input type="checkbox" id="auto" checked> Open each sign-in in this tab by itself</label></p>
<form method="post" action="${operatorPath}/failed" id="failed" hidden><input type="hidden" name="id" id="failed-id">
<p>If the provider shows an error page instead of sending you back here, say what it showed and press the button:</p>
<input type="text" name="text" maxlength="300" placeholder="What the page said (optional)"><button type="submit">The provider showed an error</button></form>
<form method="post" action="${operatorPath}/returned" id="returned" hidden><input type="hidden" name="id" id="returned-id">
<p>If the provider sent the tab to an address that is not this host (it may not load), copy that address from the address bar and paste it here:</p>
<input type="text" name="url" maxlength="8000" placeholder="https://..."><button type="submit">The browser ended on this address</button></form></div>
<h2>Done so far</h2><pre id="history" class="muted"></pre>
<p class="muted">The run revokes every token it obtained before it ends. You can also remove the verifier's access in your account settings at the provider afterwards.</p>`, {script: SCRIPT});
  }

  async function handle(req, res) {
    const url = new URL(req.url, origin);
    if (url.pathname === '/__alive') { res.writeHead(200); return res.end(); }
    if (url.pathname === callbackPath && req.method === 'GET') {
      const state = url.searchParams.get('state');
      let entry = state === null ? null : queue.find(candidate => candidate.state === state);
      // An error response without state (RFC 6749 4.1.2.1 asks for it when the
      // request had one) is matched only when exactly one request waits.
      if (!entry && state === null && queue.length === 1) entry = queue[0];
      if (!entry) return sendPage(res, 404, 'Not waiting', '<h1>Nothing is waiting for this response</h1><p>No sign-in of the run in progress has this state. Nothing was kept from this request.</p>');
      const outcome = url.searchParams.has('code') ? 'returned with a code' : url.searchParams.has('error') ? 'returned with error ' + String(url.searchParams.get('error')).slice(0, 60) : 'returned';
      settle(entry, ['sign-in.navigated', {...entry.label, url: origin + url.pathname + url.search, method: 'GET', pages: []}], outcome);
      res.writeHead(303, {location: operatorPath, 'cache-control': 'no-store', 'referrer-policy': 'no-referrer'});
      return res.end();
    }
    if (!url.pathname.startsWith('/pilot/run/')) return sendPage(res, 404, 'Not found', '<h1>Not found</h1>');
    const rest = url.pathname.slice('/pilot/run/'.length).split('/');
    if (!tokenMatches(rest[0])) return sendPage(res, 404, 'Not found', '<h1>Not found</h1><p>This is not the address of a run in progress.</p>');
    if (rest.length === 1 && req.method === 'GET') return operatorPage(res);
    if (rest[1] === 'status' && req.method === 'GET') return sendJSON(res, 200, status());
    // The browser was sent somewhere that is not this host (a client the chart
    // registered with another redirect URI): the person pastes the address
    // bar, as manual-sign-in.browser has a person do.
    if (rest[1] === 'returned' && req.method === 'POST') {
      const form = new URLSearchParams((await readBody(req, 16384)).toString('utf8'));
      const entry = queue.find(candidate => String(candidate.id) === form.get('id'));
      let pasted = null;
      try { pasted = new URL(String(form.get('url') || '').trim()); } catch { /* not a URL */ }
      if (entry && pasted && /^https?:$/.test(pasted.protocol)) settle(entry, ['sign-in.navigated', {...entry.label, url: pasted.href, method: 'GET', pages: []}], 'address pasted by the person');
      res.writeHead(303, {location: operatorPath});
      return res.end();
    }
    if (rest[1] === 'failed' && req.method === 'POST') {
      const form = new URLSearchParams((await readBody(req, 4096)).toString('utf8'));
      const entry = queue.find(candidate => String(candidate.id) === form.get('id'));
      if (entry) {
        const text = String(form.get('text') || '').slice(0, 300);
        settle(entry, ['sign-in.failed', {...entry.label, reason: 'the person reported an error page at the target' + (text ? ': ' + text : ''), url: entry.url.split('?')[0]}], 'error page', text);
      }
      res.writeHead(303, {location: operatorPath});
      return res.end();
    }
    return sendPage(res, 404, 'Not found', '<h1>Not found</h1>');
  }

  return {
    binding, token, operatorPath, callbackPath,
    operatorURL: origin + operatorPath,
    callbackURL: origin + callbackPath,
    waiting: () => queue.length,
    onChange(listener) { listeners.add(listener); },
    pending: () => queue.map(entry => ({id: entry.id, url: entry.url, consent: entry.consent})),
    // What the operator page's error button does, for a caller in this process.
    returned(id, url) {
      const entry = queue.find(candidate => candidate.id === id);
      if (entry) settle(entry, ['sign-in.navigated', {...entry.label, url, method: 'GET', pages: []}], 'address pasted by the person');
    },
    report(id, text) {
      const entry = queue.find(candidate => candidate.id === id);
      if (entry) settle(entry, ['sign-in.failed', {...entry.label, reason: 'the person reported an error page at the target' + (text ? ': ' + text : ''), url: entry.url.split('?')[0]}], 'error page', text);
    },
    async start() {
      server = http.createServer({requestTimeout: 30000}, (req, res) => handle(req, res).catch(error => { if (!res.headersSent) sendPage(res, error.status || 500, 'Error', '<h1>Error</h1>'); else res.end(); }));
      await new Promise((resolve, reject) => { server.once('error', reject); server.listen(port, '127.0.0.1', resolve); });
    },
    finish(text) { finished = text; for (const entry of [...queue]) settle(entry, ['sign-in.failed', {...entry.label, reason: 'the run ended', url: callbackPath}], 'run ended'); },
    async close() { if (server) await new Promise(resolve => { server.close(() => resolve()); server.closeAllConnections?.(); }); },
  };
}
