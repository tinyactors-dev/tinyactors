// The gateway: what the server's endpoints do, as functions over the host.
//
// - The MCP tools: reads anyone may make (skills, docs, known issues),
//   tools that need a signed-in caller (report, workaround, attachments,
//   whoami) and tools for a repository's maintainers (triage, close,
//   wontfix). Which a caller may use, the charts decide; the gateway only
//   says who the caller is.
// - The OAuth authorization server the MCP client talks to, which signs
//   people in through the GitHub App (or, with no App configured, the
//   stand-in login: pick who you are, for a private server only).
// - PUT /uploads/<id>: an attachment's bytes, out of band.
//
// Reads of issues (known_issues, get_issue) come from the catalog
// (lib/processors/catalog.mjs), which wakes no actor; what an answer says
// of an issue beyond its actor's subset (a workaround, a file's
// description) is the catalog's too.
//
// It makes every secret (codes, tokens) and hands actors only their
// hashes. A tool call's caller is the user actor's answer, through the
// token's grant; the gateway adds it to the request, and charts trust it.

import { createHash, randomBytes } from 'node:crypto';
import { imageRefusal, MAX_IMAGE_BYTES, validKey } from './news/post.mjs';
import { drawingRefusal } from './news/drawing.mjs';
import { imageName } from './news/markdown.mjs';

const hash = (text) => createHash('sha256').update(text).digest('base64url');
const secret = () => randomBytes(24).toString('base64url');
const id = () => randomBytes(6).toString('hex');
const ISSUE = /^tinyactors:([a-z0-9._-]+):([0-9]+)$/;
const NEWS_REPO = 'tinyactors-dev/tinyactors';
const IMAGE_SLOT_SECONDS = 900;
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

// A request's body, whole, or null past `limit` bytes.
async function readAtMost(chunks, limit) {
  const parts = [];
  let size = 0;
  for await (const chunk of chunks) {
    size += chunk.length;
    if (size > limit) return null;
    parts.push(chunk);
  }
  return Buffer.concat(parts);
}

// An image's type by its first bytes: png, jpeg, webp, or svg (text that
// opens with an XML declaration, a comment or <svg), or null.
export function sniffImage(bytes) {
  if (/^\uFEFF?\s*(<\?xml|<!--|<svg[\s>])/.test(bytes.subarray(0, 256).toString('utf8'))) return 'image/svg+xml';
  if (bytes.length >= 8 && bytes.subarray(0, 8).equals(Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]))) return 'image/png';
  if (bytes.length >= 3 && bytes[0] === 0xff && bytes[1] === 0xd8 && bytes[2] === 0xff) return 'image/jpeg';
  if (bytes.length >= 12 && bytes.subarray(0, 4).toString('latin1') === 'RIFF' && bytes.subarray(8, 12).toString('latin1') === 'WEBP') return 'image/webp';
  return null;
}

// Why a drawing's bytes are not one a post may hold (lib/news/drawing.mjs), or null.
function drawing(bytes) {
  let text;
  try { text = new TextDecoder('utf-8', { fatal: true }).decode(bytes); } catch { return 'the drawing is not UTF-8 text'; }
  const refusal = drawingRefusal(text);
  return refusal ? `the drawing ${refusal}` : null;
}

// A post as the API shows it: no blob keys.
function shown(post) {
  if (!post) return post;
  const { images, ...rest } = post;
  return { ...rest, images: (images ?? []).map(({ name, sha256, size, type }) => ({ name, sha256, size, type })) };
}

export { TOOLS } from './tools.mjs';
import { TOOLS } from './tools.mjs';

export const INSTRUCTIONS = 'This is the support channel of tinyactors (statecharts as actors; @tinyactors/node, ' +
  'the tinyactors Python package, tinyactors-core). When tinyactors gets in your way (wrong or missing docs, an unclear error, ' +
  'a missing or slow task, a surprising API), call known_issues first: it may have a workaround. If it is not there, ' +
  'report_issue, with the minutes it cost you and the commit you were on. Skills and docs are here too (the Skills extension, or ' +
  'list_skills and search_docs): skill://using-tinyactors/SKILL.md is how to build with it. When you fix a reported issue, ' +
  'add the git trailer Fixes-issue: tinyactors:<project>:<n> to the fixing commit on main. Sibling projects: tinyscript, a strict TypeScript and JavaScript runtime in portable C ' +
  '(https://github.com/tinyactors-dev/tinyscript), and sxml, an XML toolchain (https://github.com/tinyactors-dev/sxml).';

export class Gateway {
  // support: lib/host.mjs's Support; base: the server's URL; github: a
  // GitHubApp or null (the stand-in login); blobs; content: lib/content.mjs;
  // catalog: lib/processors/catalog.mjs's Catalog; browse: lib/browse.mjs's
  // Browser (the repository browser's reads of GitHub)
  constructor({ support, base, github = null, blobs, content, catalog, browse }) {
    Object.assign(this, { support, base, github, blobs, content, catalog, browse });
    this.misses = [];
  }

  // The protected resources a token is for (RFC 8707): MCP at the root and
  // at /mcp, one server; a token for either works at both. A trailing slash
  // names the same resource.
  get resources() { return [this.base, `${this.base}/mcp`]; }

  // --- the OAuth authorization server ----------------------------------------

  // GET /authorize: a login actor for this attempt, then off to GitHub.
  async authorize({ clientID, redirectURI, challenge, clientState, resource }) {
    if (resource !== undefined && !this.resources.includes(resource.replace(/\/$/, ''))) return { status: 400, error: 'invalid_target' };
    const state = id();
    const answer = await this.support.request('auth', 'login.start',
      { state, client: { clientID, redirectURI, challenge, clientState: clientState ?? '' } });
    if (answer.event !== 'login.started') return { status: 500, error: answer.data?.reason ?? answer.event };
    return { status: 302, location: this.github ? this.github.authorizeURL(state) : `${this.base}/login?state=${state}` };
  }

  // GET /github/callback: GitHub's code; the tracker's own code for the client.
  async githubCallback({ state, code }) {
    if (!/^[0-9a-f]{12}$/.test(String(state))) return { status: 400, error: 'unknown or expired login' };
    const issued = `${state}.${secret()}`;
    const answer = await this.support.request(`login.${state}`, 'callback', { code, codeHash: hash(issued) });
    if (answer.event === 'stale') return { status: 400, error: 'unknown or expired login' };
    if (answer.event !== 'authorized') return { status: 400, error: answer.data?.reason ?? answer.event };
    const { redirectURI, clientState } = answer.data;
    const to = new URL(redirectURI);
    to.searchParams.set('code', issued);
    if (clientState) to.searchParams.set('state', clientState);
    return { status: 302, location: to.toString(), code: issued };
  }

  // POST /token: the code and the PKCE verifier for a grant's tokens.
  async token({ code, verifier, redirectURI }) {
    const [state] = String(code ?? '').split('.');
    if (!/^[0-9a-f]{12}$/.test(state) || !verifier) return { status: 400, error: 'invalid_grant' };
    const grant = { id: id() }, access = secret(), refresh = secret();
    const answer = await this.support.request(`login.${state}`, 'token', {
      codeHash: hash(code), challenge: hash(verifier), redirectURI,
      grant: { id: grant.id, accessHash: hash(access), refreshHash: hash(refresh) } });
    if (answer.event !== 'granted') return { status: 400, error: 'invalid_grant' };
    return { status: 200, access_token: `${grant.id}.${access}`, refresh_token: `${grant.id}.${refresh}`,
             token_type: 'Bearer', expires_in: 3600 };
  }

  // POST /token with grant_type=refresh_token: both secrets rotate; an old
  // refresh token used again revokes the grant (it was copied).
  async refresh({ refreshToken }) {
    const [grantID, old] = String(refreshToken ?? '').split('.');
    if (!/^[0-9a-f]{12}$/.test(grantID)) return { status: 400, error: 'invalid_grant' };
    const access = secret(), refresh = secret();
    const answer = await this.support.request(`grant.${grantID}`, 'refresh',
      { refreshHash: hash(old ?? ''), newAccessHash: hash(access), newRefreshHash: hash(refresh) });
    if (answer.event !== 'refreshed') return { status: 400, error: 'invalid_grant' };
    return { status: 200, access_token: `${grantID}.${access}`, refresh_token: `${grantID}.${refresh}`,
             token_type: 'Bearer', expires_in: 3600 };
  }

  // Who a token stands for (the user's answer, through the grant), or null.
  // A peek leaves the user's news for the next tool call. With `refresh`
  // (the whoami tool) the user asks GitHub for its roles again before it
  // answers (at most about 8 s; then it answers with the roles it has).
  async caller(token, { peek = false, refresh = false } = {}) {
    const [grantID, access] = String(token ?? '').split('.');
    if (!/^[0-9a-f]{12}$/.test(grantID)) return null;
    const answer = await this.support.request(`grant.${grantID}`, 'authorize', { accessHash: hash(access ?? ''), peek, refresh },
                                              refresh ? 20_000 : undefined);
    return answer.event === 'caller' ? answer.data : null;
  }

  // --- uploads ------------------------------------------------------------------

  // PUT /uploads/<id>?size&sha256&expires&signature: the bytes of a slot
  // attach_file opened, by its signed link (no token: an agent never sees
  // its MCP client's). The link names the one file it takes; the upload
  // actor checks that it is its slot's, once. The gateway streams the bytes
  // into the store, counting and hashing, and stops past the declared size;
  // the actor checks the rest. `chunks` is an async iterable (the request body).
  async upload({ uploadID, query = {}, chunks }) {
    if (!/^[0-9]+\.[0-9]+\.[0-9]+$/.test(String(uploadID))) return { status: 404, error: 'no such upload' };
    const signed = this.blobs.verifyUpload(uploadID, query);
    if (!signed) return { status: 403, error: 'not a valid upload link, or it expired: attach_file gives a new one' };
    const go = await this.support.request(`upload.${uploadID}`, 'upload.begin', signed);
    if (go.event === 'stale') return { status: 404, error: 'no such upload, or it ended' };
    if (go.event !== 'upload.go') return { status: 403, error: go.data?.reason };
    const digest = createHash('sha256'), parts = [];
    let size = 0;
    for await (const chunk of chunks) {
      size += chunk.length;
      if (size > go.data.maxBytes) {
        this.support.post(`upload.${uploadID}`, 'upload.aborted', { reason: 'more bytes than declared' });
        return { status: 413, error: 'more bytes than declared' };
      }
      digest.update(chunk); parts.push(chunk);
    }
    this.blobs.put(go.data.key, Buffer.concat(parts));
    this.support.post(`upload.${uploadID}`, 'received', { size, sha256: digest.digest('hex') });
    return { status: 201, message: 'received: the file is checked now; get_issue shows it once it is attached' };
  }

  // --- MCP ----------------------------------------------------------------------

  needsCaller(name) { return TOOLS[name] && TOOLS[name].access !== 'anyone'; }

  // A tool call: {result} or {error, status}. `caller` is null for none.
  async callTool(name, args = {}, caller = null) {
    const tool = TOOLS[name];
    if (!tool) return { status: 404, error: `no tool ${name}` };
    if (tool.access !== 'anyone' && !caller) return { status: 401, error: 'sign in first' };
    // mark_fixed's repo is the commit's; the issue's comes from its identifier
    if (name === 'mark_fixed' && args.repo !== undefined) { const { repo, ...rest } = args; args = { ...rest, commitRepo: repo }; }
    if (args.id !== undefined) {
      const named = ISSUE.exec(String(args.id));
      if (!named) return { status: 400, error: `not an issue identifier: ${args.id}` };
      const { id: _, ...rest } = args;
      args = name === 'report_issue' ? { ...rest, n: Number(named[2]) } : { ...rest, repo: named[1], n: Number(named[2]) };
    }
    const result = await this.#tool(name, args, caller);
    const answered = caller && caller.unseen?.length ? { ...result, sinceYourLastVisit: caller.unseen } : result;
    // what each project's slug is called now: an issue's identifier never
    // changes, its repository's name may (the catalog keeps every name)
    return { result: this.#named(answered, this.catalog.names()) };
  }

  #named(value, names) {
    if (Array.isArray(value)) return value.map((v) => this.#named(v, names));
    if (value === null || typeof value !== 'object') return value;
    const out = Object.fromEntries(Object.entries(value).map(([k, v]) => [k, this.#named(v, names)]));
    const named = ISSUE.exec(out.id ?? '');
    return named && names[named[1]] ? { id: out.id, repo: names[named[1]], ...out } : out;
  }

  async #tool(name, args, caller) {
    const s = this.support;
    const at = new Date(s.wallNow()).toISOString();
    switch (name) {
      // reads that wake no actor
      // the Skills extension's manifest, for hosts without the extension (lib/skills.mjs)
      case 'list_skills': return { skills: this.content.skills.map(({ name, description, uri }) => ({ name, description, uri })) };
      case 'get_skill': {
        const skill = this.content.skills.find((k) => k.name === args.name);
        if (!skill) return { answer: 'refused', reason: `no skill ${args.name}`, valid: this.content.skills.map((k) => k.name) };
        const files = skill.files.map((f) => f.path);
        const path = args.path ?? 'SKILL.md';
        const file = path === 'SKILL.md' ? { text: skill.text, file: skill.skillFile } : skill.files.find((f) => f.path === path);
        if (!file) return { answer: 'refused', reason: `${skill.name} has no file ${path}`, valid: ['SKILL.md', ...files] };
        if (file.text === null) return { answer: 'refused', reason: `${path} is not text: read the resource ${file.file.uri}`, valid: ['SKILL.md', ...files] };
        return { name: skill.name, description: skill.description, path, text: file.text, files,
                 uri: file.file.uri, digest: file.file.digest, size: file.file.size };
      }
      case 'search_docs': {
        const hits = this.content.search(String(args.query ?? ''));
        if (hits.length === 0) this.misses.push(String(args.query).toLowerCase().replace(/[^a-z0-9 ]+/g, ' ').trim());
        return { hits };
      }
      case 'get_doc': {
        const doc = this.content.doc(String(args.path ?? ''));
        return doc ? { path: doc.path, title: doc.title, text: doc.text } : { answer: 'refused', reason: `no document ${args.path}` };
      }
      // reads from the projects' indexes: one actor per repository
      case 'list_projects': {
        const { data } = await s.request('tracker', 'projects.list', {});
        const answers = await Promise.all((data?.projects ?? []).map((p) => s.request('tracker', 'project.get', { repo: p.name })));
        return { projects: answers.filter((a) => a.event === 'project')
          .map(({ data: p }) => ({ repoID: p.repoID, repo: p.repo, slug: p.slug, archived: !!p.archived, components: p.components ?? [],
                    recentCommits: this.catalog.recentCommits(p.repoID) })) };
      }
      // reads of the catalog: no actor is woken
      case 'known_issues':
        return { issues: this.catalog.list({ repo: args.repo, component: args.component, state: args.state ?? 'open', query: args.query }) };
      case 'get_issue': return this.#issue(args, caller);
      // the repository browser: GitHub's, read through the App (lib/browse.mjs)
      case 'list_repositories': return this.browse.repositories(caller);
      case 'list_branches': return this.browse.branches(args.repo, caller);
      case 'list_commits': return this.browse.commits(args.repo, args.branch, args.since ?? null, caller);
      case 'whoami': return { login: caller.login, maintainerOf: caller.maintainerOf, quota: caller.quota };
      case 'report_issue': {
        const answer = this.#answer(await s.request('tracker', 'report', { ...args, at, caller }));
        return answer.answer === 'counted' ? { ...answer, workaround: this.catalog.workaround(answer.id) } : answer;
      }
      case 'attach_workaround': return this.#answer(await s.request('tracker', 'workaround', { ...args, caller }));
      case 'attach_file': {
        const answer = this.#answer(await s.request('tracker', 'attach.open', { ...args, caller }));
        if (answer.answer !== 'upload.opened') return answer;
        const { path: _, ...slot } = answer;
        const uploadURL = this.blobs.signUpload({ uploadID: slot.uploadID, size: args.size, sha256: args.sha256, ttlSeconds: slot.expiresIn });
        return { ...slot, uploadURL, how: `curl -T <file> '${uploadURL}'` };
      }
      case 'get_attachment': {
        const answer = this.#answer(await s.request('tracker', 'attachment.get', { ...args, caller }));
        return answer.answer === 'attachment' ? { ...answer, ...this.catalog.attachment(answer.upload) } : answer;
      }
      case 'triage': case 'close': case 'wontfix':
        return this.#answer(await s.request('tracker', name, { ...args, caller }));
      // a maintainer links a commit pushed without its trailer: the commit is
      // looked up in its repository (the issue's, unless another is named)
      case 'mark_fixed': {
        const commit = String(args.commit ?? '');
        if (!/^[0-9a-f]{7,40}$/i.test(commit)) {
          return { answer: 'refused', reason: `not a commit: ${commit} (a sha, full or at least 7 hexadecimal characters)` };
        }
        const { commitRepo, ...rest } = args;
        const project = commitRepo === undefined ? null : this.catalog.resolve(String(commitRepo));
        if (commitRepo !== undefined && !project) {
          return { answer: 'refused', reason: `unknown repository ${commitRepo}`, valid: this.catalog.validNames() };
        }
        const answer = this.#answer(await s.request('tracker', 'mark_fixed', {
          ...rest, commit: commit.toLowerCase(), commitRepoID: project ? Number(project.repoID) : null, note: args.note ?? null, caller }));
        if (answer.answer !== 'fixed') return answer;
        const { repoID, ...fixed } = answer;
        return { ...fixed, commitRepo: this.catalog.inventory()[String(repoID)]?.name ?? String(repoID) };
      }
      case 'delete_issue': return this.#answer(await s.request('tracker', 'issue.delete', { ...args, caller }));
      // the news: posts of tinyactors.dev (lib/news/, charts/newsroom.scxml, post.scxml, press.scxml)
      case 'list_news': return (await this.listNews(caller)).result;
      case 'get_news': return (await this.getNews(String(args.slug ?? ''), caller)).result;
      case 'save_news': return (await this.saveNews(String(args.slug ?? ''), String(args.markdown ?? ''), caller)).result;
      case 'upload_news_image': return (await this.newsImageSlot(args, caller)).result;
      case 'publish_news': return (await this.publishNews(String(args.slug ?? ''), String(args.revision ?? ''), caller)).result;
      case 'unpublish_news': return (await this.unpublishNews(String(args.slug ?? ''), caller)).result;
      case 'preview_news': return (await this.previewNews(String(args.slug ?? ''), caller)).result;
    }
    return { answer: 'refused', reason: `no tool ${name}` };
  }

  // One issue from the catalog. Anyone reads it, its workaround and how
  // many files it has; a signed-in caller also who reported it and from
  // which sessions; its reporters and its repository's maintainers its
  // files' descriptions (never a key: a download is a signed link, asked
  // of the issue one at a time).
  #issue({ repo, n }, caller) {
    const project = this.catalog.resolve(repo);
    if (!project) return { answer: 'refused', reason: `unknown repository ${repo}`, valid: this.catalog.validNames() };
    const issue = this.catalog.get(project.slug, n);
    if (!issue) return { answer: 'refused', reason: `no issue #${n} in ${project.name}` };
    if (issue.gone) return { answer: 'refused', reason: `${issue.id} was deleted` };
    const { reporterIDs, repoID, purged, occurrences, attachments, ...open } = issue;
    const reader = !!caller && (reporterIDs.includes(caller.githubID) || (caller.maintainerOf ?? []).includes(String(repoID)));
    return {
      answer: 'issue', ...open,
      ...(caller ? { occurrences } : {}),
      attachments: reader
        ? attachments.map(({ upload, name, type, kind, size, by, scan, expires }) => ({ upload, name, type, kind, size, by, scan, expires }))
        : attachments.length,
    };
  }

  // --- the news -------------------------------------------------------------------
  //
  // Each operation answers {status, result}: the HTTP API (/api/news) sends
  // the status, the MCP tool the result. Writes go to the newsroom, which
  // decides who may write (a maintainer of tinyactors-dev/tinyactors);
  // reads are the catalog's, a draft only for a maintainer.

  #newsRepoID() { return this.catalog.resolve(NEWS_REPO)?.repoID ?? null; }
  #newsWriter(caller) { const repoID = this.#newsRepoID(); return !!caller && repoID !== null && (caller.maintainerOf ?? []).map(String).includes(String(repoID)); }

  async #newsroom(event, data, caller) {
    const at = new Date(this.support.wallNow()).toISOString();
    const answer = await this.support.request('newsroom', event, { ...data, caller, at, repoID: this.#newsRepoID() });
    if (answer.event === 'timeout' || answer.event === 'stale') return { status: 503, result: { answer: 'failed', reason: 'the newsroom did not answer in time: try again' } };
    const named = { 'news.saved': 'saved', 'news.image.saved': 'image.saved' }[answer.event] ?? answer.event;
    const result = { answer: named, ...(answer.event === 'refused' || answer.event === 'failed' ? answer.data : shown(answer.data)) };
    const status = named === 'refused'
      ? (/only maintainers/.test(result.reason) ? 403 : /^no post /.test(result.reason) ? 404 : /does not know/.test(result.reason) ? 503 : 422)
      : named === 'failed' ? 503 : named === 'publishing' || named === 'unpublishing' ? 202 : 200;
    return { status, result };
  }

  async listNews(caller) {
    const writer = this.#newsWriter(caller);
    const posts = this.catalog.newsList().filter((p) => writer || p.publishedRevision !== null)
      .map(({ slug, title, description, state, published, updated, url, revision, publishedRevision }) =>
        ({ slug, title, description, state, published, updated, url, revision, publishedRevision }));
    return { status: 200, result: { answer: 'posts', posts } };
  }

  // A post: for a maintainer its Markdown, images, state and last problems;
  // for anyone else a published post's description.
  async getNews(slug, caller) {
    const post = validKey(slug) ? this.catalog.news(slug) : null;
    const writer = this.#newsWriter(caller);
    if (!post || (!writer && post.publishedRevision === null)) return { status: 404, result: { answer: 'refused', reason: `no post ${slug}` } };
    if (writer) return { status: 200, result: { answer: 'post', ...shown(post) } };
    const { slug: s, title, description, state, published, updated, url, revision, publishedRevision } = post;
    return { status: 200, result: { answer: 'post', slug: s, title, description, state, published, updated, url, revision, publishedRevision } };
  }

  saveNews(slug, markdown, caller) {
    if (markdown.length > 512 * 1024) return { status: 413, result: { answer: 'refused', reason: 'a post is at most 512 KiB of Markdown' } };
    return this.#newsroom('news.save', { slug, markdown }, caller);
  }
  publishNews(slug, revision, caller) { return this.#newsroom('news.publish', { slug, revision }, caller); }
  unpublishNews(slug, caller) { return this.#newsroom('news.unpublish', { slug }, caller); }

  async previewNews(slug, caller) {
    const post = validKey(slug) ? this.catalog.news(slug) : null;
    if (!post || (!this.#newsWriter(caller) && post.publishedRevision === null)) return { status: 404, result: { answer: 'refused', reason: `no post ${slug}` } };
    return { status: 200, result: { answer: 'preview', slug, revision: post.revision, ...post.preview } };
  }

  // upload_news_image (and POST /api/news/:slug/images/:name): a signed
  // slot for one image's bytes, as attach_file's, and how many of them the
  // server holds from an upload in pieces that stopped (`received`): a
  // client resumes by opening a slot again.
  async newsImageSlot({ slug, name, type, size, sha256 }, caller) {
    const file = { name: imageName(String(name ?? '')), type: String(type ?? ''), size: Number(size), sha256: String(sha256 ?? '').toLowerCase() };
    const refusal = imageRefusal(file);
    if (refusal) return { status: 422, result: { answer: 'refused', reason: refusal } };
    const allowed = await this.#newsroom('news.check', { slug: String(slug ?? '') }, caller);
    if (allowed.result.answer !== 'allowed') return allowed;
    const expires = Math.floor(this.blobs.now() / 1000) + IMAGE_SLOT_SECONDS;
    const key = this.#slotKey(slug, file, caller, expires);
    const query = new URLSearchParams({ type: file.type, size: String(file.size), sha256: file.sha256, by: String(caller.githubID),
                                        login: caller.login, expires: String(expires), signature: this.blobs.signature(key, expires) });
    const uploadURL = `${this.base}/api/news/${slug}/images/${file.name}?${query}`;
    // the bytes of this image an earlier upload in pieces left: send from there
    this.#dropExpired();
    const received = this.#pieces.get(this.#imageIdentity(slug, file, caller))?.received ?? 0;
    return { status: 200, result: { answer: 'upload.opened', slug, name: file.name, method: 'PUT', maxBytes: file.size,
                                    expiresIn: IMAGE_SLOT_SECONDS, uploadURL, received, how: `curl -T <file> '${uploadURL}'` } };
  }
  // The image a slot takes, whoever opened it for whatever expiry: the
  // bytes a slow upload has sent so far are held under it, so a new slot
  // for the same image resumes them.
  #imageIdentity(slug, file, caller) {
    return `news-image:${slug}/${file.name}:${file.type}:${file.size}:${file.sha256}:${caller.githubID}:${caller.login}`;
  }
  #slotKey(slug, file, caller, expires) { return `${this.#imageIdentity(slug, file, caller)}:${expires}`; }

  // The slot a signed link names, or null (another link, or expired).
  #signedSlot(slug, name, query) {
    const file = { name: String(name), type: String(query.type ?? ''), size: Number(query.size), sha256: String(query.sha256 ?? '') };
    const signer = { githubID: Number(query.by), login: String(query.login ?? '') };
    if (!this.blobs.verify(this.#slotKey(slug, file, signer, query.expires), query.expires, query.signature)) return null;
    return { file, signer, identity: this.#imageIdentity(slug, file, signer), expires: Number(query.expires) };
  }
  static #badLink = { status: 403, result: { answer: 'refused', reason: 'not a valid upload link, or it expired: upload_news_image gives a new one' } };

  // The bytes of images on their way in pieces, by identity: { expires,
  // bytes (the declared size), received }. Each is dropped at the expiry of
  // the last slot that sent to it; a restart drops them all, and the
  // client, asking the length, starts again from 0.
  #pieces = new Map();
  #dropExpired() {
    const now = this.blobs.now() / 1000;
    for (const [identity, held] of this.#pieces) if (!(held.expires > now)) this.#pieces.delete(identity);
  }
  // How many images are on their way in pieces (for the tests).
  get imagesInPieces() { this.#dropExpired(); return this.#pieces.size; }

  // PUT /api/news/:slug/images/:name: the bytes, by a slot's signed link
  // (`query`) or with the caller's token (the type from the request's
  // content type). The bytes are counted, hashed and their kind read from
  // their first bytes before the post hears of them; the same bytes again
  // change nothing.
  //
  // By a signed link they may come in pieces (`offset=N`, the bytes from N
  // on), for an uplink that loses a long request: a piece starts where the
  // bytes held so far end, or earlier with the same bytes there (a piece
  // sent again after its answer was lost); anything else is 409 with the
  // length held, which opening a slot again answers too. A piece that does not reach the declared size answers the
  // length (upload.received); the one that does is checked and saved as a
  // whole PUT is. With no offset the body is the whole image.
  async newsImage({ slug, name, query = {}, contentType, chunks, caller }) {
    if (query.signature) return this.#newsImagePiece({ slug, name, query, chunks });
    if (query.offset !== undefined) return { status: 400, result: { answer: 'refused', reason: 'pieces (offset) need upload_news_image\'s signed link' } };
    if (!caller) return { status: 401, result: { answer: 'refused', reason: 'sign in, or use upload_news_image\'s signed link' } };
    const allowed = await this.#newsroom('news.check', { slug }, caller);
    if (allowed.result.answer !== 'allowed') return allowed;
    const bytes = await readAtMost(chunks, MAX_IMAGE_BYTES);
    if (!bytes) return { status: 413, result: { answer: 'refused', reason: `an image is at most ${MAX_IMAGE_BYTES} bytes (5 MB)` } };
    const type = String(contentType ?? '').split(';')[0].trim();
    return this.#saveImage(slug, { name: imageName(String(name)), type, size: bytes.length, sha256: sha256(bytes) }, bytes, caller);
  }

  async #newsImagePiece({ slug, name, query, chunks }) {
    this.#dropExpired();
    const slot = this.#signedSlot(slug, name, query);
    if (!slot) return Gateway.#badLink;
    const { file, identity } = slot;
    const whole = query.offset === undefined;
    const offset = whole ? 0 : Number(query.offset);
    if (!whole && !(/^[0-9]+$/.test(String(query.offset)) && offset <= file.size))
      return { status: 400, result: { answer: 'refused', reason: `offset ${query.offset} is not a byte of the image: 0 to ${file.size}` } };
    const piece = await readAtMost(chunks, file.size - offset);
    if (!piece) return { status: 413, result: { answer: 'refused', reason: 'more bytes than declared' } };
    if (whole && piece.length !== file.size) return { status: 422, result: { answer: 'refused', reason: 'the bytes are not the ones the slot was opened for (size or sha256)' } };
    let held = this.#pieces.get(identity);
    const received = held?.received ?? 0;
    const end = offset + piece.length;
    // the part of the piece the server holds already must be the same bytes
    const overlap = Math.min(end, received) - offset;
    if (offset > received || (overlap > 0 && !held.bytes.subarray(offset, offset + overlap).equals(piece.subarray(0, overlap))))
      return { status: 409, result: { answer: 'refused', reason: `the bytes held end at ${received}: send from there`, received, size: file.size } };
    if (!held) this.#pieces.set(identity, held = { expires: slot.expires, bytes: Buffer.alloc(file.size), received: 0 });
    held.expires = Math.max(held.expires, slot.expires);
    if (end > held.received) { piece.copy(held.bytes, held.received, overlap); held.received = end; }
    if (end < file.size) return { status: 200, result: { answer: 'upload.received', received: held.received, size: file.size } };
    // the whole image, now or again (a last piece whose answer was lost)
    if (sha256(held.bytes) !== file.sha256) {
      this.#pieces.delete(identity);
      return { status: 422, result: { answer: 'refused', reason: 'the bytes are not the ones the slot was opened for (sha256): send them again from 0', received: 0, size: file.size } };
    }
    // the slot was opened for a maintainer, which the newsroom checks again
    const caller = { ...slot.signer, maintainerOf: [String(this.#newsRepoID())] };
    const saved = await this.#saveImage(slug, { ...file, name: imageName(file.name) }, held.bytes, caller);
    if (saved.status === 422) this.#pieces.delete(identity);
    return saved;
  }

  // An image's bytes, whole and counted: refused unless they are the image
  // they say, then stored by hash and given to the post.
  async #saveImage(slug, file, bytes, caller) {
    const refusal = imageRefusal(file) ?? (sniffImage(bytes) !== file.type ? `the bytes are not ${file.type || 'an image'}: ${sniffImage(bytes) ?? 'not png, jpeg, webp or svg'}` : null)
      ?? (file.type === 'image/svg+xml' ? drawing(bytes) : null);
    if (refusal) return { status: 422, result: { answer: 'refused', reason: refusal } };
    const key = `news/${slug}/${file.sha256}`;
    this.blobs.put(key, bytes);
    return this.#newsroom('news.image', { slug, ...file, key }, caller);
  }

  // An actor's answer as a tool's: its event is the answer. No answer in
  // time, or no actor, is a failure the caller can retry.
  #answer({ event, data }) {
    if (event === 'timeout' || event === 'stale' || event === 'unanswered')
      return { answer: 'failed', reason: 'the tracker did not answer in time' };
    return { answer: event, ...(data ?? {}) };
  }
}
