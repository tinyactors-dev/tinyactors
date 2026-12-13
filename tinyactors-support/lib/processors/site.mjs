// The site processor: the website's I/O for the press (charts/press.scxml).
// A checkout of tinyactors-dev/tinyactors on the VM, where a build writes
// the posts' files, runs the website's build as the check, commits on main
// with the writer as author, pushes with the GitHub App's installation
// token, deploys with the Cloudflare token and fetches the live pages.
//
//   site.prepare {jobs, commit}  -> site.prepared {commit} | site.unchanged {commit} | site.refused {stage, problems}
//   site.push {commit}           -> site.pushed {commit} | site.refused {stage, problems}
//   site.deploy {commit, keys}   -> site.deployed {} | site.refused {stage, problems}
//   site.verify {checks}         -> site.verified {results: [{slug, ok, status}]}
//
// A failed build leaves main as origin has it (the checkout reset, nothing
// pushed); a push the remote refuses is rebased once and pushed again.
// Each post's Markdown is converted here, with the site's pages (a link to
// tinyactors.dev names its page) and the author's portrait, by the same
// lib/news/markdown.mjs the post chart checks it with.
//
// A post's key names its site (lib/news/post.mjs, SITES): its files go to
// that site's directory, each site a build touched is built, and each site
// the commit changed is deployed, with the sites of the posts the deploy
// names (`keys`): a deploy of main as it is (unchanged, main has the
// posts from an earlier push) is of commit main's head, whose diff may not
// cover them. `site.unchanged` names main's head.

import { execFile } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync, appendFileSync } from 'node:fs';
import { join } from 'node:path';
import { convert, escapeXML } from '../news/markdown.mjs';
import { author as authorOf, DEFAULT_SITE as DEFAULT, parseKey, SITES } from '../news/post.mjs';

const MiB = 1024 * 1024;
const COMMITTER = { name: 'tinyactors-support', email: 'support@tinyactors.dev' };

// A command's {code, stdout, stderr}; never throws.
export function run(command, args, { cwd, env, timeout = 900_000 } = {}) {
  return new Promise((resolve) => {
    execFile(command, args, { cwd, env: { ...process.env, ...env }, timeout, maxBuffer: 64 * MiB }, (error, stdout, stderr) => {
      resolve({ code: error ? (typeof error.code === 'number' ? error.code : 1) : 0, stdout: String(stdout), stderr: String(stderr || (error && !stdout ? error.message : '')) });
    });
  });
}

// The pages of the site's content: path -> id (a link to tinyactors.dev names its page).
export function pagesOf(content) {
  const pages = {};
  const walk = (dir) => {
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
      const path = join(dir, entry.name);
      if (entry.isDirectory()) walk(path);
      else if (entry.name.endsWith('.xml')) {
        const head = readFileSync(path, 'utf8').slice(0, 4096);
        const tag = /<page\b[^>]*>/.exec(head);
        if (!tag) continue;
        const id = /\bid="([^"]+)"/.exec(tag[0]), at = /\bpath="([^"]+)"/.exec(tag[0]);
        if (id && at) pages[at[1]] = id[1];
      }
    }
  };
  if (existsSync(content)) walk(content);
  return pages;
}

// The lines of a failed command worth showing: the last ones, at most 40.
function tail(result) {
  return `${result.stderr}\n${result.stdout}`.split('\n').map((l) => l.trimEnd()).filter((l) => l).slice(-40);
}

export class Site {
  // checkout: the clone of tinyactors-dev/tinyactors; remote: where it pushes and fetches
  // token: () => the installation token (a promise), or null (a remote that needs none)
  // cloudflareToken: the deploy's CLOUDFLARE_API_TOKEN; blobs: the images' bytes
  // build, deploy: [command, args], run in website/; fetch: the live pages'
  constructor({ checkout, remote = 'https://github.com/tinyactors-dev/tinyactors.git', branch = 'main', token = null,
                cloudflareToken = null, blobs, build = ['mise', ['run', 'build']], deploy = ['mise', ['run', 'deploy']],
                fetch: fetcher = globalThis.fetch, portrait = null, run: runner = run, log = () => {} }) {
    Object.assign(this, { checkout, remote, branch, token, cloudflareToken, blobs, buildCommand: build, deployCommand: deploy,
                          fetch: fetcher, run: runner, log });
    // the author's portrait when the site has none: GitHub's avatar
    this.portrait = portrait ?? (async (login) => {
      const response = await this.fetch(`https://github.com/${encodeURIComponent(login)}.png?size=96`);
      if (!response.ok) throw new Error(`https://github.com/${login}.png answers ${response.status}`);
      return Buffer.from(await response.arrayBuffer());
    });
  }

  // A site's directory in the checkout (SITES), e.g. website/sites/tinyscript.
  directory(site) { return join(this.checkout, SITES[site].directory); }

  // The sites whose files `paths` (relative to the checkout) change: each
  // path's site is the one with the longest directory it is under.
  static sitesOf(paths) {
    const found = new Set();
    for (const path of paths) {
      const site = Object.keys(SITES).filter((s) => path.startsWith(`${SITES[s].directory}/`))
        .sort((a, b) => SITES[b].directory.length - SITES[a].directory.length)[0];
      if (site) found.add(site);
    }
    return [...found].sort();
  }

  // What the posts write in every site: its content and its published URLs.
  static paths() { return Object.values(SITES).flatMap((s) => [`${s.directory}/content`, `${s.directory}/published-urls.txt`]); }

  async #git(args, options = {}) {
    // the committer is the server (a rebase commits too); a post's commit names its writer as author
    const env = { GIT_TERMINAL_PROMPT: '0', GIT_COMMITTER_NAME: COMMITTER.name, GIT_COMMITTER_EMAIL: COMMITTER.email,
                  GIT_AUTHOR_NAME: COMMITTER.name, GIT_AUTHOR_EMAIL: COMMITTER.email, ...(options.env ?? {}) };
    if (options.auth && this.token) {
      // the token as a header, never in a URL or an argument a process list shows
      const value = Buffer.from(`x-access-token:${await this.token()}`).toString('base64');
      Object.assign(env, { GIT_CONFIG_COUNT: '1', GIT_CONFIG_KEY_0: 'http.extraHeader', GIT_CONFIG_VALUE_0: `Authorization: Basic ${value}` });
    }
    return this.run('git', args, { cwd: options.cwd ?? this.checkout, env, timeout: 900_000 });
  }

  async #reset() {
    if (!existsSync(join(this.checkout, '.git'))) {
      mkdirSync(this.checkout, { recursive: true });
      const cloned = await this.#git(['clone', '--quiet', '--branch', this.branch, this.remote, '.'], { auth: true });
      if (cloned.code !== 0) return cloned;
    }
    const fetched = await this.#git(['fetch', '--quiet', this.remote, this.branch], { auth: true });
    if (fetched.code !== 0) return fetched;
    await this.#git(['checkout', '--quiet', '-B', this.branch, 'FETCH_HEAD']);
    await this.#git(['reset', '--quiet', '--hard', 'FETCH_HEAD']);
    return this.#git(['clean', '-fdq', '--', ...Site.paths()]);
  }

  // The author's portrait as the page names it: content/images/LOGIN.jpg,
  // .png or .webp, the first there is; else GitHub's avatar, written as .png.
  async #portraitOf(writer, website) {
    const a = authorOf(writer);
    const login = a.src.slice('../images/'.length).replace(/\.jpg$/, '');
    for (const ext of ['jpg', 'png', 'webp']) {
      if (existsSync(join(website, 'content', 'images', `${login}.${ext}`))) return { ...a, src: `../images/${login}.${ext}` };
    }
    const bytes = await this.portrait(a.login);
    mkdirSync(join(website, 'content', 'images'), { recursive: true });
    writeFileSync(join(website, 'content', 'images', `${login}.png`), bytes);
    return { ...a, src: `../images/${login}.png` };
  }

  // The ids of the audiences a site's site.xml defines: whom its posts are for.
  static audiencesOf(website) {
    const file = join(website, 'content', 'site.xml');
    const ids = existsSync(file) ? [...readFileSync(file, 'utf8').matchAll(/<audience\s+id="([^"]+)"/g)].map((m) => m[1]) : [];
    return ids.length ? ids.join(' ') : undefined;
  }

  async #write(job) {
    const { site, slug } = parseKey(job.slug);
    const website = this.directory(site);
    const pages = pagesOf(join(website, 'content'));
    const post = join(website, 'content', 'news', `${slug}.xml`);
    const images = join(website, 'content', 'images', 'news', slug);
    rmSync(images, { recursive: true, force: true });
    if (job.action === 'unpublish') { rmSync(post, { force: true }); return []; }
    let author;
    try { author = await this.#portraitOf(job.author ?? job.writer, website); } catch (error) {
      return [{ slug: job.slug, line: 0, message: `the author's portrait: ${error.message}` }];
    }
    const uploaded = Object.fromEntries(job.images.map((i) => [i.name, i]));
    const converted = convert(job.markdown, { slug, date: job.day, author, images: uploaded, sections: job.sections, pages,
                                              origin: SITES[site].origin, audiences: Site.audiencesOf(website) });
    if (converted.problems.length) return converted.problems.map((p) => ({ slug: job.slug, ...p }));
    const problems = [];
    mkdirSync(images, { recursive: true });
    for (const image of job.images) {
      const bytes = await this.blobs.get(image.key);
      if (!bytes) { problems.push({ slug: job.slug, line: 0, message: `the image ${image.name} is no longer stored: upload it again` }); continue; }
      writeFileSync(join(images, image.name), bytes);
    }
    mkdirSync(join(website, 'content', 'news'), { recursive: true });
    writeFileSync(post, converted.xml);
    const urls = join(website, 'published-urls.txt');
    const path = `/news/${slug}/`;
    const listed = existsSync(urls) ? readFileSync(urls, 'utf8') : '';
    if (!listed.split('\n').includes(path)) appendFileSync(urls, `${listed && !listed.endsWith('\n') ? '\n' : ''}${path}\n`);
    return problems;
  }

  // A build's problems, each with its post when the output names it.
  #buildProblems(result, jobs) {
    return tail(result).map((line) => {
      const job = jobs.find((j) => line.includes(`news/${parseKey(j.slug).slug}`));
      const at = job && new RegExp(`news/${parseKey(job.slug).slug}\\.xml:(\\d+)`).exec(line);
      return { ...(job ? { slug: job.slug } : {}), line: 0, message: at ? `${line} (line ${at[1]} of the page's XML)` : line };
    });
  }

  async prepare({ jobs, commit }) {
    const reset = await this.#reset();
    if (reset.code !== 0) return { event: 'site.refused', data: { stage: 'checkout', problems: [{ line: 0, message: `git fetch: ${tail(reset).join(' ')}` }] } };
    const problems = [];
    for (const job of jobs) problems.push(...await this.#write(job));
    if (problems.length) { await this.#reset(); return { event: 'site.refused', data: { stage: 'convert', problems } }; }
    for (const site of [...new Set(jobs.map((j) => parseKey(j.slug).site))].sort()) {
      const built = await this.run(this.buildCommand[0], this.buildCommand[1], { cwd: this.directory(site) });
      if (built.code !== 0) {
        await this.#reset();
        return { event: 'site.refused', data: { stage: 'build', problems: this.#buildProblems(built, jobs.filter((j) => parseKey(j.slug).site === site)) } };
      }
    }
    // only the paths there are: git add refuses a pathspec that matches nothing
    await this.#git(['add', '-A', '--', ...Site.paths().filter((path) => existsSync(join(this.checkout, path)))]);
    const staged = await this.#git(['diff', '--cached', '--quiet']);
    if (staged.code === 0) return { event: 'site.unchanged', data: { commit: await this.#head() } };
    const who = commit.author ?? COMMITTER;
    const committed = await this.#git(['commit', '--quiet', '-m', `${commit.subject}\n\n${commit.body ?? ''}`.trimEnd()], {
      env: { GIT_AUTHOR_NAME: who.name, GIT_AUTHOR_EMAIL: who.email },
    });
    if (committed.code !== 0) { await this.#reset(); return { event: 'site.refused', data: { stage: 'commit', problems: [{ line: 0, message: tail(committed).join(' ') }] } }; }
    return { event: 'site.prepared', data: { commit: await this.#head() } };
  }

  async #head() { return (await this.#git(['rev-parse', 'HEAD'])).stdout.trim(); }

  // The push; refused (main moved), the commit rebased on it once and pushed again.
  async push() {
    const target = `HEAD:refs/heads/${this.branch}`;
    let pushed = await this.#git(['push', '--quiet', this.remote, target], { auth: true });
    if (pushed.code !== 0) {
      this.log(`site: the push was refused, rebasing: ${tail(pushed).join(' ')}`);
      const fetched = await this.#git(['fetch', '--quiet', this.remote, this.branch], { auth: true });
      const rebased = fetched.code === 0 ? await this.#git(['rebase', '--quiet', 'FETCH_HEAD']) : fetched;
      if (rebased.code !== 0) {
        await this.#git(['rebase', '--abort']);
        await this.#reset();
        return { event: 'site.refused', data: { stage: 'push', problems: [{ line: 0, message: `main moved and the commit does not rebase on it: ${tail(rebased).join(' ')}` }] } };
      }
      pushed = await this.#git(['push', '--quiet', this.remote, target], { auth: true });
      if (pushed.code !== 0) {
        await this.#reset();
        return { event: 'site.refused', data: { stage: 'push', problems: [{ line: 0, message: `the push was refused twice: ${tail(pushed).join(' ')}` }] } };
      }
    }
    return { event: 'site.pushed', data: { commit: await this.#head() } };
  }

  // `commit`: what to deploy (checked out when the checkout is elsewhere);
  // absent, the checkout's HEAD. `keys`: the posts it carries.
  async deploy({ commit = null, keys = [] } = {}) {
    if (!this.cloudflareToken) return { event: 'site.refused', data: { stage: 'deploy', problems: [{ line: 0, message: 'no CLOUDFLARE_API_TOKEN on the server' }] } };
    if (commit && commit !== await this.#head()) {
      const checked = await this.#git(['checkout', '--quiet', commit]);
      if (checked.code !== 0) return { event: 'site.refused', data: { stage: 'deploy', problems: [{ line: 0, message: `git checkout ${commit}: ${tail(checked).join(' ')}` }] } };
    }
    const changed = await this.#git(['diff', '--name-only', 'HEAD~1', 'HEAD']);
    const sites = [...new Set([...Site.sitesOf(changed.stdout.split('\n').filter(Boolean)), ...(keys ?? []).map((key) => parseKey(key).site)])].sort();
    for (const site of sites.length ? sites : [DEFAULT]) {
      const deployed = await this.run(this.deployCommand[0], this.deployCommand[1], { cwd: this.directory(site), env: { CLOUDFLARE_API_TOKEN: this.cloudflareToken } });
      if (deployed.code !== 0) return { event: 'site.refused', data: { stage: 'deploy', problems: tail(deployed).slice(-10).map((message) => ({ line: 0, message: `${site}: ${message}` })) } };
    }
    return { event: 'site.deployed', data: {} };
  }

  // Each page as it should be: a published post answers 200 with its
  // title; a removed one answers 404 or redirects to /news/.
  async verify({ checks }) {
    const results = [];
    for (const check of checks) {
      let status = 0, ok = false;
      try {
        const response = await this.fetch(`${check.url}?v=${Date.now()}`, { redirect: 'manual', headers: { 'cache-control': 'no-cache' } });
        status = response.status;
        if (check.present) ok = status === 200 && (await response.text()).includes(escapeXML(check.title).replace(/&quot;/g, '"'));
        else ok = status === 404 || ((status === 301 || status === 302 || status === 308) && /\/news\/$/.test(response.headers.get('location') ?? ''));
      } catch { status = 0; }
      results.push({ slug: check.slug, ok, status });
    }
    return { event: 'site.verified', data: { results } };
  }

  processor = async (event, data) => {
    switch (event) {
      case 'site.prepare': return this.prepare(data);
      case 'site.push': return this.push(data);
      case 'site.deploy': return this.deploy(data);
      case 'site.verify': return this.verify(data);
    }
    return null;
  };
}
