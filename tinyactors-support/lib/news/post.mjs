// A news post's rules, for the post and newsroom charts (QuickJS: modules
// of the image) and the server alike: its revision, its problems and its
// share preview, which images it takes, what it may publish, and what the
// press writes for it. Pure functions of their arguments.

import { sha256 } from './sha256.mjs';
import { convert, IMAGE_NAME, imageName, SLUG } from './markdown.mjs';

// The sites news is published on, each with its origin and the directory
// of the repository it is built in (website/kit/README.md). A post's key
// names its site: the slug alone on tinyactors.dev, `<site>.<slug>` on
// another ("tinyscript.first-release"), so every post tinyactors.dev had
// keeps its key, and a key with no dot is never another site's. A writer's
// vault says which: a note in the news folder's tinyscript/ is tinyscript's.
export const SITES = {
  tinyactors: { origin: 'https://tinyactors.dev', directory: 'website' },
  tinyscript: { origin: 'https://tinyscript.tinyactors.dev', directory: 'website/sites/tinyscript' },
};
export const DEFAULT_SITE = 'tinyactors';
export function parseKey(key) {
  const at = String(key).indexOf('.');
  return at < 0 ? { site: DEFAULT_SITE, slug: String(key) } : { site: String(key).slice(0, at), slug: String(key).slice(at + 1) };
}
export function keyOf(site, slug) { return site === DEFAULT_SITE ? slug : `${site}.${slug}`; }
export function validKey(key) {
  if (typeof key !== 'string') return false;
  const k = parseKey(key);
  return Object.prototype.hasOwnProperty.call(SITES, k.site) && validSlug(k.slug) && keyOf(k.site, k.slug) === key;
}
export const IMAGE_TYPES = { 'image/png': 'png', 'image/jpeg': 'jpg', 'image/webp': 'webp', 'image/svg+xml': 'svg' };
export const MAX_IMAGE_BYTES = 5 * 1024 * 1024;
// A drawing is written into its page: smaller than a picture.
export const MAX_DRAWING_BYTES = 512 * 1024;
// What a search result shows whole (the share card's rules).
export const TITLE_MAX = 60;
export const DESCRIPTION_MIN = 50;
export const DESCRIPTION_MAX = 160;

// A post's page: its site's origin, then /news/<slug>/.
export function url(key) { const k = parseKey(key); return `${SITES[k.site].origin}/news/${k.slug}/`; }
export function validSlug(slug) { return typeof slug === 'string' && SLUG.test(slug) && slug.length <= 64; }

// The revision of a draft: the hash of its Markdown and its images (each
// name with its bytes' hash), so a publish names exactly what the writer saw.
export function revision(markdown, images) {
  const names = Object.keys(images || {}).sort();
  const listed = names.map((name) => `${name} ${images[name].sha256}`).join('\n');
  return sha256(`${markdown}\n\u0000images\n${listed}`).slice(0, 16);
}

// The day of an ISO time: what a post's <published> says.
export function day(at) { return String(at || '').slice(0, 10) || '1970-01-01'; }

// The writer as the page names them: their GitHub name (else their
// login), a portrait under content/images/ by their login in lowercase
// (the site processor names the file it finds, or fetches), their GitHub page.
export function author(writer) {
  const login = writer && writer.login ? String(writer.login) : 'tinyactors';
  return { name: (writer && writer.name) || login, login,
           src: `../images/${login.toLowerCase().replace(/[^a-z0-9-]/g, '-')}.jpg`, href: `https://github.com/${login}` };
}

// Why an image is refused before any byte is kept, or null.
// (`file.name` as the site keeps it: imageName.)
export function imageRefusal(file) {
  if (imageName(file.name) !== file.name) return `name ${file.name} as ${imageName(file.name)}`;
  if (!IMAGE_NAME.test(String(file.name))) return `${file.name} is not an image name: lowercase words joined by "-", then .png, .jpg, .webp or .svg`;
  const ext = IMAGE_TYPES[file.type];
  if (!ext) return `${file.type} is not an image the site shows: image/png, image/jpeg, image/webp or image/svg+xml`;
  if (String(file.name).split('.').pop() !== ext) return `${file.name} is ${file.type}: name it .${ext}`;
  if (!(file.size > 0)) return 'an empty file';
  if (ext === 'svg' && file.size > MAX_DRAWING_BYTES) return `${file.size} bytes: a drawing is at most ${MAX_DRAWING_BYTES} bytes (512 KB)`;
  if (file.size > MAX_IMAGE_BYTES) return `${file.size} bytes: an image is at most ${MAX_IMAGE_BYTES} bytes (5 MB)`;
  if (!/^[0-9a-f]{64}$/.test(String(file.sha256))) return 'sha256 is not 64 hexadecimal digits';
  return null;
}

// The share card a link to the post shows, by the site's rules: its
// title, its description, its image (or the site's default card) and its
// URL, with what to fix for a search result or a card to show it whole.
export function preview(slug, m, images) {
  const fix = [];
  const title = m.title || '';
  const description = m.description || '';
  if (!title) fix.push('give the post a title in its front matter');
  else if (title.length > TITLE_MAX) fix.push(`shorten the title to ${TITLE_MAX} characters (it has ${title.length}): a search result cuts it`);
  if (!description) fix.push('give the post a description in its front matter');
  else if (description.length > DESCRIPTION_MAX) fix.push(`shorten the description to ${DESCRIPTION_MAX} characters (it has ${description.length}): a search result cuts it`);
  else if (description.length < DESCRIPTION_MIN) fix.push(`lengthen the description to at least ${DESCRIPTION_MIN} characters (it has ${description.length}): say what the reader learns`);
  let image = null;
  if (!m.shareImage) fix.push('set share_image to a picture: without it the card shows the site\'s default picture');
  else if (!images || !images[m.shareImage]) fix.push(`upload ${m.shareImage}, the share image`);
  else image = { name: m.shareImage, url: `${SITES[parseKey(slug).site].origin}/assets/images/news/${parseKey(slug).slug}/${m.shareImage}` };
  return { title, description, image, url: url(slug), ok: fix.length === 0, fix };
}

// A draft checked: its meaning, its problems (the conversion's, with their
// lines), its share preview, its revision and its sections' ids (those of
// the published revision kept by position).
export function check(slug, markdown, images, sections) {
  const own = parseKey(slug).slug;
  const converted = convert(markdown, { slug: own, images, sections: sections || [] });
  const problems = converted.problems.slice();
  if (converted.meta.slug !== own && validSlug(converted.meta.slug))
    problems.unshift({ line: 1, message: `the front matter's slug is ${converted.meta.slug}, and this post is ${own}: a post keeps its slug` });
  return { meta: converted.meta, problems, preview: preview(slug, converted.meta, images), revision: revision(markdown, images),
           sections: converted.sections };
}

// --- a post's variables: one object, p ------------------------------------------------

// A post with nothing yet.
export function fresh(slug) {
  return { slug, state: 'draft', markdown: '', images: {}, revision: revision('', {}), problems: [], title: '', description: '',
           draft: false, preview: preview(slug, {}, {}), sections: [], publishedRevision: null, published: null,
           publishedSections: [], author: null, writer: null, asked: null, failure: null, updated: null };
}

// A post as the catalog had it (a rebuild): a build it was waiting for is lost.
export function restore(slug, row) {
  const p = Object.assign(fresh(slug), row || {}, { slug });
  if (p.state === 'publishing' || p.state === 'unpublishing')
    return Object.assign(p, { state: 'failed', asked: null,
      failure: { stage: 'restart', problems: [{ line: 0, message: 'the server restarted during the build: publish again' }] } });
  return current(p);
}

// A post after its host was restored from a snapshot, given its catalog
// row: the row is the truth (it is written before any answer), so a post
// that differs from it, having lost what came after the snapshot, takes
// it as a rebuild would; one that matches it stays as it is.
export function reconcile(p, row) {
  if (!row || JSON.stringify(row) === JSON.stringify(p)) return p;
  return restore(p.slug, row);
}

// A post as the rules of this server see it: a draft saved under older
// rules is checked again, so its problems and preview are today's.
export function current(p) { return p && p.markdown ? checked(p) : p; }

// The draft again, checked.
function checked(p) {
  const c = check(p.slug, p.markdown, p.images, p.publishedSections);
  return Object.assign({}, p, { revision: c.revision, problems: c.problems, title: c.meta.title, description: c.meta.description,
                                draft: c.meta.draft, preview: c.preview, sections: c.sections });
}

export function saved(p, markdown, caller, at) {
  return checked(Object.assign({}, p, { markdown: String(markdown), writer: who(caller), updated: at || null }));
}

// An image's bytes are the blob store's; the post keeps its hash, size,
// type and key. The same bytes again change nothing.
export function sameImage(p, file) { return !!p.images[file.name] && p.images[file.name].sha256 === file.sha256; }
export function withImage(p, file, caller, at) {
  const images = Object.assign({}, p.images);
  images[file.name] = { sha256: file.sha256, size: file.size, type: file.type, key: file.key };
  return checked(Object.assign({}, p, { images, writer: who(caller), updated: at || null }));
}

export function who(caller) {
  return caller ? { login: caller.login, githubID: caller.githubID, name: caller.name || null } : null;
}

export function building(p) { return p.state === 'publishing' || p.state === 'unpublishing'; }

// What a reader of the API sees of a post.
export function view(post) {
  const p = current(post);
  return { slug: p.slug, state: p.state, revision: p.revision, publishedRevision: p.publishedRevision, published: p.published,
           title: p.title, description: p.description, url: url(p.slug), problems: p.problems, preview: p.preview,
           images: images(p.images), failure: p.failure, waiting: p.waiting || null, updated: p.updated };
}

// Why a publish of `asked` is refused, or null.
export function publishRefusal(p, asked) {
  if (building(p)) return `a build of ${p.slug} is running: wait for it (get_news shows its state)`;
  if (!p.markdown) return 'nothing to publish: save a draft first';
  if (asked !== p.revision) return `the draft is at revision ${p.revision}, not ${asked}: publish what you saw after saving it again`;
  const problems = current(p).problems;
  if (problems.length) return `the draft has ${problems.length} problem${problems.length === 1 ? '' : 's'} to fix first`;
  if (p.draft) return 'the front matter says draft: true';
  return null;
}
// A publish of the revision a build is publishing now (the same note,
// published from a second device): the build already does what it asks.
export function alreadyPublishing(p, asked) { return p.state === 'publishing' && p.asked === asked; }
export function alreadyPublished(p, asked) { return p.state === 'published' && p.publishedRevision === asked && asked === p.revision; }

export function unpublishRefusal(p) {
  if (building(p)) return `a build of ${p.slug} is running: wait for it (get_news shows its state)`;
  if (p.publishedRevision === null && p.state !== 'failed') return `${p.slug} is not on the site`;
  return null;
}

// The post asking the press for a build; `day` the day it is first published.
export function publishing(p, caller, at) {
  return Object.assign({}, p, { state: 'publishing', asked: p.revision, author: p.author || who(caller), failure: null, waiting: null,
                                published: p.published || day(at), updated: at || null });
}
export function unpublishing(p, caller, at) { return Object.assign({}, p, { state: 'unpublishing', failure: null, waiting: null, updated: at || null, writer: who(caller) }); }

// The press still trying (press.waiting {problem, commit}): the site has
// not confirmed the build yet, and why. The post stays building.
export function waiting(p, w) {
  return Object.assign({}, p, { waiting: { message: "the site hasn't confirmed it yet", problem: w.problem || null, commit: w.commit || null } });
}
export function waitingChanged(p, w) {
  const now = p.waiting || {};
  return JSON.stringify(now.problem || null) !== JSON.stringify(w.problem || null) || (now.commit || null) !== (w.commit || null);
}

// What the press writes for a post: its Markdown, which the site processor
// converts (with the site's pages and the author's portrait), its images by
// their keys in the blob store, its sections' ids; or the post removed.
export function job(p, caller) {
  const shown = convert(p.markdown, { slug: parseKey(p.slug).slug, images: p.images }).images;
  return { slug: p.slug, action: 'publish', revision: p.revision, markdown: p.markdown,
           images: shown.map((name) => ({ name, key: p.images[name].key, sha256: p.images[name].sha256 })),
           sections: p.publishedSections, title: p.title, url: url(p.slug), day: p.published,
           author: p.author || who(caller), writer: who(caller) };
}
export function removal(p, caller) {
  return { slug: p.slug, action: 'unpublish', revision: null, markdown: null, images: [], sections: [], title: p.title || p.slug,
           url: url(p.slug), day: null, author: null, writer: who(caller) };
}

// The press's answer. `o`: press.outcome's {action, revision, ok, stage, commit, problems}.
export function outcome(p, o, at) {
  const failed = { state: 'failed', asked: null, waiting: null, failure: { stage: o.stage || 'build', problems: o.problems || [], commit: o.commit || null } };
  if (!o.ok) return Object.assign({}, p, failed, { updated: at || p.updated });
  if (o.action === 'unpublish') return Object.assign({}, p, { state: 'draft', asked: null, publishedRevision: null, failure: null, waiting: null, updated: at || p.updated });
  const sections = convert(p.markdown, { slug: parseKey(p.slug).slug, images: p.images, sections: p.publishedSections }).sections;
  return checked(Object.assign({}, p, { state: 'published', asked: null, failure: null, waiting: null,
    publishedRevision: o.revision, publishedSections: o.revision === p.revision ? sections : p.publishedSections, updated: at || p.updated }));
}

// The catalog's record of a post: all of it, so a rebuild spawns it again.
export function record(kind, p) { return { kind, key: `news:${p.slug}`, record: p }; }

export function images(map) { return Object.keys(map || {}).sort().map((name) => Object.assign({ name }, map[name])); }

// --- the newsroom ------------------------------------------------------------------

// Who may write news: a maintainer of tinyactors-dev/tinyactors (its
// GitHub id, which the gateway names), as GitHub gave the caller.
export function maySpeak(caller, repoID) {
  return !!caller && repoID !== null && repoID !== undefined && (caller.maintainerOf || []).map(String).indexOf(String(repoID)) >= 0;
}

export function replyTo(ev) { return (ev.data && ev.data.replyTo) || ev.origin; }
export function forwarded(ev) { return Object.assign({}, ev.data, { replyTo: replyTo(ev) }); }
export function addr(name) { return 'tinyactors://support/@' + name; }
export function put(map, key, value) { const m = Object.assign({}, map); m[key] = value; return m; }
export function drop(map, key) { const m = Object.assign({}, map); delete m[key]; return m; }
export function has(map, key) { return Object.prototype.hasOwnProperty.call(map || {}, key); }

// The spawn in flight for a slug, or null.
export function spawning(creating, slug) {
  const found = Object.keys(creating).filter((sid) => creating[sid].slug === slug);
  return found.length ? found[0] : null;
}

// Why a writer's request cannot reach a post, or null.
// `repoID`: tinyactors-dev/tinyactors's GitHub id, which the gateway names.
export function refusal(ev, posts) {
  const d = ev.data || {};
  const repoID = d.repoID;
  if (repoID === null || repoID === undefined) return 'the tracker does not know tinyactors-dev/tinyactors yet: try again in a minute';
  if (!maySpeak(d.caller, repoID)) return 'only maintainers of tinyactors-dev/tinyactors write news';
  if (!validKey(d.slug)) return `${d.slug} is not a post: its slug (lowercase words joined by "-", at most 64 characters), or <site>.<slug> for ${Object.keys(SITES).filter((s) => s !== DEFAULT_SITE).join(', ')}`;
  if ((ev.name === 'news.publish' || ev.name === 'news.unpublish') && !has(posts, d.slug)) return `no post ${d.slug}`;
  return null;
}
