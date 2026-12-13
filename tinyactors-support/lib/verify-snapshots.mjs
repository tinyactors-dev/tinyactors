// Support initiates both requests. A peer can ask about a session, never
// supply an address, select a field or send an event to the actor.
import { setTimeout as wait } from 'node:timers/promises';
import { validKey } from './news/post.mjs';

const count = value => Number.isSafeInteger(value) && value >= 0 ? value : undefined;
const size = value => value && typeof value === 'object' ? Object.keys(value).length : 0;
const status = (state, states) => states.includes(state) ? state : undefined;

// No project names (the inventory includes private repositories), drafts,
// people, auth charts, uploads, free text or values from nested records.
const fields = new Map([
  ['tracker', v => ({ repositories: size(v.repos), starting: size(v.starting) })],
  ['project', v => ({ issues: size(v.index), queued: size(v.queue), creating: size(v.creating) })],
  ['issue', v => ({ n: count(v.n), reports: count(v.count), files: size(v.files),
    state: status(v.state, ['new', 'triaged', 'fixed', 'regressed', 'closed', 'wontfix']) })],
  ['newsroom', v => ({ posts: size(v.posts), creating: size(v.creating), waiting: size(v.early) })],
  ['post', ({ p, held }) => ({
    state: status(p?.state, ['draft', 'publishing', 'published', 'failed', 'unpublishing']),
    waiting: size(held),
    ...(typeof p?.publishedRevision === 'string' && /^[a-f0-9]{16}$/.test(p.publishedRevision)
      ? { publishedRevision: p.publishedRevision,
          slug: validKey(p.slug) ? p.slug : undefined } : {}),
  })],
  ['press', v => ({ queued: size(v.queue), jobs: size(v.jobs), attempt: count(v.attempt), pushes: count(v.pushes) })],
]);

// SCXML configuration contains chart-defined state identifiers only.
function states(value) {
  if (typeof value === 'string') return [value];
  return Object.entries(value ?? {}).flatMap(([name, nested]) => [name, ...states(nested)]);
}

async function snapshot(host, actor) {
  const session = BigInt(actor.slice('support/'.length));
  if (session > 0xffffffffffffffffn) throw new Error();
  const { chart } = await host.actorGet({ session });
  const select = fields.get(chart);
  if (!select) throw new Error();
  const [{ value }, { variables }] = await Promise.all([host.actorState({ session }), host.actorContext({ session })]);
  return { configuration: states(value), variables: select(variables) };
}

export async function pollSnapshots(host, url, signal, request = fetch) {
  const options = ms => ({ redirect: 'error', cache: 'no-store', signal: AbortSignal.any([signal, AbortSignal.timeout(ms)]) });
  const response = await request(url, options(15000));
  if (!response.ok) { await response.body?.cancel(); throw new Error('poll failed'); }
  const chunks = [];
  let length = 0;
  for await (const chunk of response.body) {
    length += chunk.length;
    if (length > 16384) throw new Error('oversized poll');
    chunks.push(chunk);
  }
  const { requests } = JSON.parse(Buffer.concat(chunks).toString());
  if (!Array.isArray(requests) || requests.length > 8) throw new Error('invalid batch');
  for (const { id, actor } of requests) {
    signal.throwIfAborted();
    if (!(Number.isSafeInteger(id) || (typeof id === 'string' && id.length && id.length <= 128))) continue;
    if (typeof actor !== 'string' || !/^support\/[1-9][0-9]{0,19}$/.test(actor)) continue;
    const result = await snapshot(host, actor).catch(() => ({ error: 'Snapshot unavailable' }));
    const reply = await request(url, { ...options(4000), method: 'POST', headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ id, actor, ...result }) });
    await reply.body?.cancel();
    if (!reply.ok) throw new Error('answer failed');
  }
}

export function startSnapshots(host, traces, endpoint, log) {
  if (!endpoint) return;
  let url;
  try {
    url = new URL(endpoint);
    if (!['https:', 'http:'].includes(url.protocol) || url.username || url.password || url.search || url.hash ||
      (url.protocol === 'http:' && !['127.0.0.1', '[::1]'].includes(url.hostname)) ||
      url.origin !== new URL(traces).origin) throw new Error();
  } catch {
    log('Verify snapshots disabled. Use the same private HTTPS or loopback origin as telemetry.');
    return;
  }
  const controller = new AbortController();
  const { signal } = controller;
  async function run() {
    let failed = false;
    while (!signal.aborted) {
      try {
        await pollSnapshots(host, url, signal);
        failed = false;
      } catch {
        if (!signal.aborted && !failed) log('Verify snapshots unavailable. Retrying.');
        failed = true;
      }
      await wait(failed ? 5000 : 250, null, { ref: false, signal }).catch(() => {});
    }
  }
  const done = run();
  return () => { controller.abort(); return done; };
}
