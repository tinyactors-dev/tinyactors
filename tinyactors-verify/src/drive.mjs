// Drive mode's adapter: a request of a driven link (the world file's
// <drive>) made of the live system too, over HTTP, with the link's test
// account. It decides nothing: the world file's <request> says how an
// event and its data become a request, and the answer is the event the
// world file names (`response`) with { status, body }, as the shadow's
// gateway answers.
//
//   <request event="post.publish" method="POST" path="/api/news/{slug}/publish" json="revision"/>
//
// `{field}` in the path is the request data's field, URL-encoded; `body`
// names the field sent as the body (`type` its content type, text by
// default); `json` the fields sent as a JSON object. The body answered is
// JSON when it parses, else its text.

export class Drive {
  // target: the live system's base URL; tokens: { link id: bearer token }
  constructor(world, { target, tokens = {}, fetch: fetching = fetch }) {
    this.target = String(target).replace(/\/+$/, '');
    this.tokens = tokens;
    this.fetch = fetching;
    this.byLink = new Map();
    for (const drive of world.drives) for (const link of drive.links) this.byLink.set(link, drive);
  }

  drives(link) {
    return this.byLink.has(link);
  }

  // The live system's answer to `event` with `data` on `link`: { event, data }.
  // A request the world file does not map, or one the network refuses, throws.
  async perform(link, event, data) {
    const drive = this.byLink.get(link);
    const request = drive.requests.find((r) => r.event === event);
    if (!request) throw new Error(`drive: ${link} has no <request event="${event}">`);
    const fields = data && typeof data === 'object' ? data : {};
    const path = request.path.replace(/\{([^}]+)\}/g, (_, name) => encodeURIComponent(String(fields[name] ?? '')));
    const headers = {};
    if (this.tokens[link]) headers.authorization = `Bearer ${this.tokens[link]}`;
    let body;
    if (request.body) {
      body = String(fields[request.body] ?? '');
      headers['content-type'] = request.type ?? 'text/plain; charset=utf-8';
    } else if (request.json) {
      body = JSON.stringify(Object.fromEntries(request.json.map((name) => [name, fields[name] ?? null])));
      headers['content-type'] = 'application/json';
    }
    const response = await this.fetch(`${this.target}${path}`, { method: request.method, headers, body });
    const text = await response.text();
    let parsed = text;
    try { parsed = JSON.parse(text); } catch { /* text */ }
    return { event: drive.answer, data: { status: response.status, body: parsed } };
  }
}
