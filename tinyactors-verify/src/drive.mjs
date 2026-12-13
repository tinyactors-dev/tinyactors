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
//
// A <seed> starts the shadow where the live system is: before the run,
// `seed()` reads its `path` (with the `token` link's token) and, when
// `each` names an array of the answer and `detail` a path, reads each
// item's detail in its place ({field} from the item). The answer is the
// spawn param `param` of each processor `into` names.
//
//   <seed path="/api/news" each="posts" detail="/api/news/{slug}" into="catalog site" param="news"/>

export class Drive {
  // target: the live system's base URL; tokens: { link id: bearer token }
  constructor(world, { target, tokens = {}, fetch: fetching = fetch }) {
    this.target = String(target).replace(/\/+$/, '');
    this.tokens = tokens;
    this.fetch = fetching;
    this.byLink = new Map();
    this.seeds = world.drives.flatMap((drive) => drive.seeds);
    this.seeded = {}; // processor name → { param: value }
    for (const drive of world.drives) for (const link of drive.links) this.byLink.set(link, drive);
  }

  // Reads every <seed> of the live system; a refusal (not 2xx) throws.
  async seed() {
    for (const seed of this.seeds) {
      const read = async (path) => {
        const headers = seed.token && this.tokens[seed.token] ? { authorization: `Bearer ${this.tokens[seed.token]}` } : {};
        const response = await this.fetch(`${this.target}${path}`, { method: 'GET', headers });
        const text = await response.text();
        if (response.status < 200 || response.status > 299) throw new Error(`drive: seed ${path} answered ${response.status}: ${text.slice(0, 200)}`);
        return JSON.parse(text);
      };
      const value = await read(seed.path);
      if (seed.each && seed.detail) value[seed.each] = await Promise.all((value[seed.each] ?? []).map((item) => read(fill(seed.detail, item))));
      for (const name of seed.into) this.seeded[name] = { ...this.seeded[name], [seed.param]: value };
    }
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
    const path = fill(request.path, fields);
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

// A path's {field}s from `fields`, URL-encoded.
const fill = (path, fields) => path.replace(/\{([^}]+)\}/g, (_, name) => encodeURIComponent(String(fields[name] ?? '')));
