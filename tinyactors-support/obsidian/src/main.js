"use strict";

// tinyactors news: the Obsidian end of tinyactors-support's news API
// (docs/adr/0023-news-published-from-obsidian.md, decisions 6 to 9).
//
// Plain JavaScript, bundled by build.mjs into the main.js Obsidian loads,
// with tinyactors.wasm and the charts beside it. What a post is lives in
// ./core.js (no Obsidian in it); what happens over time lives in actors,
// one chart each, on @tinyactors/wasm's "ecmascript" datamodel (QuickJS):
//
//   login.scxml        signing in with GitHub through tinyactors-support
//                      (OAuth 2.1, PKCE), refreshing the token one at a time
//   publication.scxml  a note on its way: images, draft, publish, the build
//   updater.scxml      the plugin keeping itself up to date, and going back
//
// This file is the Obsidian wiring: commands, settings, notices, the news
// panel (what ./panel.js makes of a note's post, with its share preview),
// and the few things only the app can do (read files, resolve links, make
// requests, keep secrets, open the browser).

const obsidian = require("obsidian");
const core = require("./core.js");
const { startPublications } = require("./publications.js");
const { startLogin, deviceSecrets } = require("./login.js");
const { startUpdater } = require("./updates.js");
const { tinyactors } = require("./actors.js");
const panel = require("./panel.js");

const { NewsError, StaleCache, IMAGE_TYPES, PICTURE_TYPES, SLUG } = core;
const PROTOCOL = "tinyactors-news";
// A workspace event: one instance of the plugin stored tokens (the updater
// reloads the plugin; a sign-in the old instance was finishing ends there).
const TOKENS_STORED = "tinyactors-news:tokens-stored";

const DEFAULTS = {
  // tinyactors-support: the news API, the sign-in, the plugin's updates
  server: "https://mcp.tinyactors.dev",
  // where posts are read
  site: "https://tinyactors.dev",
  // news notes live here: new posts, imports, and links between posts
  newsFolder: "News",
  // whom the tokens in the secret storage are for, and until when the
  // access token is good; never a token (they live in the secret storage)
  account: { login: "", expiresAt: null },
  // note path -> slug it was last published under, to notice a rename
  published: {},
  // publications on their way: note path -> {path, slug, since}
  outbox: {},
  // the updater: `skip` is the version gone back from
  updates: { auto: true, skip: null }
};

// Views earlier versions registered, which a saved workspace may still hold.
const RETIRED_VIEWS = ["tinyactors-news-share-preview"];

// The charts and the module a release needs beside main.js.
const RUNS_ON = ["tinyactors.wasm", "publication.scxml", "login.scxml", "updater.scxml", "release.json"];

class NewsPlugin extends obsidian.Plugin {
  async onload() {
    this.settings = Object.assign({}, DEFAULTS, await this.loadData());
    for (const key of ["account", "published", "outbox", "updates"]) this.settings[key] = Object.assign({}, DEFAULTS[key], this.settings[key]);
    // publications started here and not ended: note path -> the actor's
    // last progress ({phase} or {event, data}), for the news panel
    this.inFlight = new Map();
    // each note's last publish from here: note path -> {outcome, message,
    // problems, lines, at}, for the news panel
    this.last = new Map();
    this.settingsTab = new NewsSettings(this.app, this);
    this.addSettingTab(this.settingsTab);

    // obsidian://tinyactors-news?code=...&state=...: the end of a sign-in,
    // handed over by https://mcp.tinyactors.dev/obsidian/callback.
    this.registerEvent(this.app.workspace.on(TOKENS_STORED, (from) => {
      if (from !== this && this.signing) this.signing.then((login) => login.found(), () => {});
    }));
    this.registerObsidianProtocolHandler(PROTOCOL, (params) => {
      this.logins().then((login) => login.callback(params), (error) => new obsidian.Notice(`Could not finish signing in.\n${error.message}`));
    });

    this.app.workspace.onLayoutReady(async () => {
      this.forgetOldViews();
      try {
        if (await this.completeFromServer()) return; // reloading into the release it fetched
      } catch (error) {
        new obsidian.Notice(`tinyactors news: could not fetch the files it runs on.\n${error.message}`, 10000);
        return;
      }
      this.logins().catch((error) => console.error("tinyactors-news: login", error));
      this.resumePublications();
      this.startUpdates().catch((error) => console.error("tinyactors-news: updater", error));
    });

    this.addRibbonIcon("newspaper", "Publish to tinyactors news", () => {
      const file = this.activeNote();
      if (file) this.publishNote(file);
      else new obsidian.Notice("Open a news note to publish it.");
    });
    this.addRibbonIcon("panel-right-open", "Open news panel", () => this.showPanel());

    const commands = [
      ["new-post", "New news post", { callback: () => this.newPost(core.DEFAULT_SITE) }],
      // a post of another site is a note in its folder (News/tinyscript/)
      ...Object.keys(core.SITES).filter((site) => site !== core.DEFAULT_SITE)
        .map((site) => [`new-post-${site}`, `New news post on ${new URL(core.SITES[site]).host}`, { callback: () => this.newPost(site) }]),
      ["open-news-panel", "Open news panel", { callback: () => this.showPanel() }],
      ["publish-note", "Publish current note", { checkCallback: (checking) => this.withNote(checking, (file) => this.publishNote(file)) }],
      ["cancel-publishing", "Stop publishing current note", { checkCallback: (checking) => this.withNote(checking, (file) => this.cancelPublishing(file)) }],
      ["unpublish-note", "Unpublish current note", { checkCallback: (checking) => this.withNote(checking, (file) => this.confirmUnpublish(file)) }],
      ["open-on-site", "Open current note on the site", { checkCallback: (checking) => this.withNote(checking, (file) => window.open(this.postURL(file))) }],
      ["import-posts", "Import posts from the site", { callback: () => this.importPosts() }],
      ["insert-image", "Insert image", { editorCallback: (editor, view) => this.insertImage(editor, view.file) }],
      ["set-share-image", "Set share image", { checkCallback: (checking) => this.withNote(checking, (file) => this.setShareImage(file)) }],
      ["set-mood-image", "Set mood image", { checkCallback: (checking) => this.withNote(checking, (file) => this.setMoodImage(file)) }],
      ["sign-in", "Sign in", { callback: () => this.signIn() }],
      ["sign-out", "Sign out", { callback: () => this.logins().then((login) => login.signOut()) }],
      ["check-for-updates", "Check for a new version of this plugin", { callback: () => (this.updater ? this.updater.check() : new obsidian.Notice("The updater is not running.")) }],
      ["go-back", "Go back to the previous version of this plugin", { callback: () => this.goBack() }]
    ];
    for (const [id, name, how] of commands) this.addCommand({ id, name, ...how });

    this.registerView(NEWS_PANEL, (leaf) => new NewsPanelView(leaf, this));
    this.registerEvent(
      this.app.workspace.on("file-menu", (menu, file) => {
        if (!(file instanceof obsidian.TFile) || file.extension !== "md" || !this.isNews(file)) return;
        menu.addItem((item) => item.setTitle("Publish to tinyactors news").setIcon("newspaper").onClick(() => this.publishNote(file)));
      })
    );
  }

  // The news panel in the right sidebar (a drawer on a phone), made the
  // first time, revealed, following `file` or else the note open now.
  async showPanel(file = this.activeNote()) {
    let leaf = this.app.workspace.getLeavesOfType(NEWS_PANEL)[0];
    if (!leaf) {
      leaf = this.app.workspace.getRightLeaf(false);
      if (!leaf) return;
      await leaf.setViewState({ type: NEWS_PANEL, active: false });
    }
    await this.app.workspace.revealLeaf(leaf); // a deferred view is loaded by its reveal
    if (file && leaf.view instanceof NewsPanelView && (!leaf.view.file || leaf.view.file.path !== file.path)) leaf.view.follow(file);
  }

  // Something about a note changed (null: about every note): each open
  // panel showing it draws again, asking the server and for the preview
  // when `what` says so.
  panelsChanged(path, what = {}) {
    for (const leaf of this.app.workspace.getLeavesOfType(NEWS_PANEL))
      if (leaf.view instanceof NewsPanelView) leaf.view.changed(path, what);
  }

  // A workspace saved with a view this plugin no longer has (the share
  // preview pane, now the news panel's) restores it as a leaf nobody
  // draws: closed here.
  forgetOldViews() {
    const leaves = [];
    this.app.workspace.iterateAllLeaves((leaf) => {
      const type = (leaf.getViewState && leaf.getViewState().type) || (leaf.view && leaf.view.getViewType && leaf.view.getViewType());
      if (RETIRED_VIEWS.includes(type)) leaves.push(leaf);
    });
    for (const leaf of leaves) leaf.detach();
  }

  onunload() {
    this.unloaded = true;
    for (const started of [this.started, this.signing]) if (started) started.then((s) => s.close(), () => {});
    if (this.updater) this.updater.close();
  }

  // -- helpers ----------------------------------------------------------------

  base() {
    return this.settings.server.replace(/\/+$/, "");
  }

  activeNote() {
    const file = this.app.workspace.getActiveFile();
    return file && file.extension === "md" ? file : null;
  }

  withNote(checking, action) {
    const file = this.activeNote();
    if (!file) return false;
    if (!checking) action(file);
    return true;
  }

  folder() {
    return (this.settings.newsFolder || DEFAULTS.newsFolder).replace(/^\/+|\/+$/g, "");
  }

  isNews(file) {
    return file.path.startsWith(`${this.folder()}/`);
  }

  frontmatterOf(file) {
    const cache = this.app.metadataCache.getFileCache(file);
    return (cache && cache.frontmatter) || {};
  }

  // The site a news note is published on: its folder's (News/tinyscript/).
  siteFor(file) {
    return core.siteOf(file.path, this.folder());
  }

  // A news note's post: its key, the slug alone on tinyactors.dev.
  slugFor(file) {
    return core.keyOf(this.siteFor(file), core.slugOf(file, this.frontmatterOf(file)));
  }

  postURL(file) {
    return core.postURL(this.slugFor(file), this.settings.site);
  }

  // The WebAssembly module, read once from the plugin's folder.
  wasm() {
    if (!this.wasmBytes) this.wasmBytes = this.app.vault.adapter.readBinary(`${this.manifest.dir}/tinyactors.wasm`);
    return this.wasmBytes;
  }

  chart(name) {
    return this.app.vault.adapter.read(`${this.manifest.dir}/${name}`);
  }

  // The news API, signed with the login actor's token; a 401 asks it for a fresh one.
  async api() {
    const login = await this.logins();
    return core.client({ server: this.settings.server, request: obsidian.requestUrl, token: login.token, refresh: login.refresh });
  }

  // -- signing in --------------------------------------------------------------

  // The login actor (charts/login.scxml), started once.
  logins() {
    if (!this.signing) {
      this.signing = (async () => {
        await tinyactors.init(await this.wasm());
        const app = this.app;
        return startLogin({
          chart: await this.chart("login.scxml"),
          server: this.settings.server,
          clientID: `${this.base()}/obsidian/client.json`,
          redirectURI: `${this.base()}/obsidian/callback`,
          request: obsidian.requestUrl,
          secrets: deviceSecrets({
            secretStorage: app.secretStorage || null,
            local: typeof app.loadLocalStorage === "function" ? { load: (key) => app.loadLocalStorage(key), save: (key, value) => app.saveLocalStorage(key, value) } : null
          }),
          remembered: this.settings.account,
          remember: async (account) => {
            // Unloaded mid-request (a reload): data.json is the new instance's now.
            if (this.unloaded) return;
            this.settings.account = { login: account.login || "", expiresAt: account.expiresAt ?? null };
            await this.saveData(this.settings);
          },
          open: (url) => window.open(url),
          onReport: (report) => this.loginReported(report),
          onTokens: () => app.workspace.trigger(TOKENS_STORED, this)
        });
      })();
      this.signing.catch(() => (this.signing = null));
    }
    return this.signing;
  }

  async signIn() {
    const login = await this.logins();
    new obsidian.Notice("Signing in: finish in the browser, with GitHub.");
    login.signIn();
  }

  loginReported(report) {
    const was = this.loginStatus && this.loginStatus.state;
    this.loginStatus = report;
    if (report.state === "signed-in" && was !== "signed-in" && was !== undefined && was !== "starting")
      new obsidian.Notice(`Signed in to tinyactors news as ${report.login || "(unknown)"}.`);
    if (report.state === "signed-out" && report.message) new obsidian.Notice(`tinyactors news: signed out.\n${report.message}`, 10000);
    if (this.settingsTab && this.settingsTab.containerEl.isShown()) this.settingsTab.display();
    this.panelsChanged(null, { server: true });
  }

  signedIn() {
    return this.loginStatus && this.loginStatus.state === "signed-in";
  }

  // -- publishing ----------------------------------------------------------------

  // The publication actors (charts/publication.scxml), started on first use.
  publications() {
    if (!this.started) {
      this.started = (async () => {
        const publications = await startPublications({
          wasm: await this.wasm(),
          chart: await this.chart("publication.scxml"),
          api: () => this.currentAPI,
          outbox: {
            remember: async (entry) => {
              this.stage(entry.key, "remembering");
              this.settings.outbox[entry.key] = { path: entry.path, slug: entry.slug, since: entry.since };
              await this.saveData(this.settings);
            },
            forget: async (key) => {
              delete this.settings.outbox[key];
              await this.saveData(this.settings);
            }
          },
          onProgress: (key, event, data) => this.progress(key, event, data)
        });
        this.registerDomEvent(window, "online", () => publications.online());
        return publications;
      })();
      this.started.catch(() => (this.started = null));
    }
    return this.started;
  }

  // The actor's progress goes to the news panel; a step that changes what
  // the server holds (the draft saved, the build started) has the panel
  // ask the server again.
  progress(key, event, data) {
    if (!this.inFlight.has(key)) return;
    this.inFlight.set(key, { event, data });
    const asked = event === "building" || (event === "sending" && (data.step === "publish" || data.step === "watching"));
    this.panelsChanged(key, { server: asked, preview: event === "sending" && data.step === "publish" && data.attempt === 1 });
  }

  // What publishNote is doing before the actor runs, for the news panel
  // (panel.js's PHASES); the actor's own progress replaces it.
  stage(path, phase) {
    if (!this.inFlight.has(path) || !this.inFlight.get(path).phase) return;
    this.inFlight.set(path, { phase });
    this.panelsChanged(path);
  }

  // An image of prepare()'s, as bytes.
  readImage(image) {
    return this.app.vault.readBinary(image.file);
  }

  async prepareFresh(file) {
    for (let attempt = 1; ; attempt++) {
      const text = await this.app.vault.read(file);
      const cache = this.app.metadataCache.getFileCache(file);
      try {
        if (!cache) throw new StaleCache("the note changed while it was being read; try again in a moment");
        return core.prepare({ file, text, cache }, {
          resolve: (link, source) => this.app.metadataCache.getFirstLinkpathDest(link, source),
          parse: obsidian.parseYaml,
          dump: obsidian.stringifyYaml,
          isNews: (target) => this.isNews(target),
          slugFor: (target) => this.slugFor(target),
          siteOf: (target) => this.siteFor(target)
        });
      } catch (error) {
        if (!(error instanceof StaleCache) || attempt >= 8) throw error;
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
    }
  }

  cancelPublishing(file) {
    const entry = this.settings.outbox[file.path];
    if (!entry) return new obsidian.Notice("This note is not being published.");
    this.publications().then((p) => p.cancel(entry.slug));
  }

  // The note open in the editor, the cursor at `line` (1-based) and
  // scrolled to; on a phone the sidebar's drawer closes over it.
  async openAtLine(file, line) {
    const workspace = this.app.workspace;
    let leaf = workspace.getLeavesOfType("markdown").find((l) => l.view && l.view.file && l.view.file.path === file.path);
    if (!leaf) {
      leaf = workspace.getLeaf(false);
      await leaf.openFile(file);
    }
    const state = leaf.getViewState();
    if (state.state && state.state.mode !== "source") await leaf.setViewState({ ...state, state: { ...state.state, mode: "source" } });
    workspace.setActiveLeaf(leaf, { focus: true });
    const editor = leaf.view && leaf.view.editor;
    if (!editor) return;
    const at = { line: Math.max(0, Math.min(line - 1, editor.lastLine())), ch: 0 };
    editor.setCursor(at);
    editor.scrollIntoView({ from: at, to: at }, true);
    editor.focus();
    if (obsidian.Platform && obsidian.Platform.isMobile && workspace.rightSplit) workspace.rightSplit.collapse();
  }

  // The panel says how it goes; a Notice only points at it.
  async publishNote(file) {
    if (this.inFlight.has(file.path)) return new obsidian.Notice("This note is already on its way: see the news panel.");
    this.inFlight.set(file.path, { phase: "preparing" });
    this.last.delete(file.path);
    new obsidian.Notice("Publishing… see the news panel.");
    this.showPanel(file);
    this.panelsChanged(file.path);
    let lines = null;
    try {
      this.stage(file.path, "signing");
      this.currentAPI = await this.api();
      if (!this.currentAPI.base || !(await this.logins()).token()) throw new NewsError("not signed in: run \"Sign in\" first");
      this.stage(file.path, "reading");
      const prepared = await this.prepareFresh(file);
      lines = prepared.lines;
      this.stage(file.path, "starting");
      const publications = await this.publications();
      const outcome = await publications.publish({
        key: file.path,
        path: file.path,
        slug: prepared.slug,
        prepared,
        readBinary: (image) => this.readImage(image)
      });
      this.last.set(file.path, { outcome: outcome.outcome, message: outcome.message || null, problems: outcome.problems || [], lines, at: Date.now() });
      if (outcome.outcome === "cancelled") return new obsidian.Notice("Publishing stopped. The post on the site is as it was.");
      if (outcome.outcome === "stopped-watching" && outcome.waiting)
        return new obsidian.Notice(`Stopped watching after a day. The website hasn't confirmed the post yet (${(outcome.waiting.problem && outcome.waiting.problem.message) || "its build is still running"}), and the server keeps trying: the news panel shows its state.`, 8000);
      if (outcome.outcome === "stopped-watching")
        return new obsidian.Notice("Stopped watching here. The publish was sent, so the post may still go live: the news panel shows its state and can unpublish it.", 8000);
      if (outcome.outcome === "failed") return new obsidian.Notice(panel.failureNotice((outcome.problems || []).length, outcome.message), 8000);
      const previous = this.settings.published[file.path];
      this.settings.published[file.path] = prepared.slug;
      await this.saveData(this.settings);
      this.announce(prepared.slug, outcome, previous && previous !== prepared.slug ? previous : null);
    } catch (error) {
      const known = error instanceof NewsError;
      const problems = known ? error.message.split("\n") : [`unexpected error: ${error.message}`];
      // The note's own problems (prepare's) name the note's lines; a
      // refusal from before the actor ran has no lines at all.
      this.last.set(file.path, { outcome: "refused", message: problems[0], problems, lines, at: Date.now() });
      new obsidian.Notice(problems.length > 1 ? panel.failureNotice(problems.length) : `Not published: ${problems[0]}. See the news panel.`, 8000);
      if (!known) console.error("tinyactors-news", error);
    } finally {
      this.inFlight.delete(file.path);
      this.panelsChanged(file.path, { server: true, preview: true });
    }
  }

  announce(slug, outcome, renamedFrom) {
    const url = (outcome.post && outcome.post.url) || core.postURL(slug, this.settings.site);
    const fragment = document.createDocumentFragment();
    fragment.append(`Published${outcome.post && outcome.post.draft ? " as a draft" : ""}: `);
    const link = fragment.createEl ? fragment.createEl("a", { text: url, href: url }) : null;
    if (!link) fragment.append(url);
    if (renamedFrom) fragment.append(`\nThis note used to be "${renamedFrom}"; that post is still up. Unpublish it if you meant to rename it.`);
    new obsidian.Notice(fragment, renamedFrom ? 15000 : 8000);
  }

  // Publications the app was closed in the middle of: published again from
  // the note as it is now, which is what pressing Publish would do.
  resumePublications() {
    for (const [path, entry] of Object.entries(this.settings.outbox || {})) {
      const file = this.app.vault.getAbstractFileByPath(path);
      if (!(file instanceof obsidian.TFile)) {
        delete this.settings.outbox[path];
        this.saveData(this.settings);
        continue;
      }
      new obsidian.Notice(`Picking up where publishing left off: ${entry.slug}`);
      this.publishNote(file);
    }
  }

  confirmUnpublish(file) {
    const slug = this.slugFor(file);
    new ConfirmModal(this.app, {
      title: "Unpublish this post?",
      body: `This takes ${this.postURL(file)} off the site (the website is built and deployed without it). The draft stays on the server, and the note in your vault is not touched.`,
      action: "Unpublish",
      onConfirm: () => this.unpublishSlug(slug, file.path)
    }).open();
  }

  async unpublishSlug(slug, path) {
    try {
      await (await this.api()).unpublish(slug);
      if (path) delete this.settings.published[path];
      await this.saveData(this.settings);
      new obsidian.Notice(`Unpublishing "${slug}"… see the news panel.`);
      if (path) {
        const file = this.app.vault.getAbstractFileByPath(path);
        if (file instanceof obsidian.TFile) this.showPanel(file);
      }
    } catch (error) {
      new obsidian.Notice(error.status === 404 ? `"${slug}" is not on the site.` : `Not unpublished.\n${error.message}`, 15000);
    }
    this.panelsChanged(path, { server: true });
  }

  // -- new posts and imports ------------------------------------------------------

  // A new post in `site`'s folder of the news folder.
  newPost(site) {
    new NewPostModal(this.app, async (entered) => {
      const note = core.newPostNote(entered, obsidian.stringifyYaml);
      if (note.problems.length) return note.problems;
      const path = `${core.siteFolder(this.folder(), site)}/${note.fileName}`;
      if (this.app.vault.getAbstractFileByPath(path)) return [`There is already a note called ${path}.`];
      if (!entered.confirmedReplace) {
        try {
          const key = core.keyOf(site, note.slug);
          const existing = await (await this.api()).get(key);
          if (existing) return { confirm: `The server already has a post at ${core.postURL(key, this.settings.site)} ("${existing.title || note.slug}"). Publishing this note would replace it.` };
        } catch (_) {}
      }
      await this.ensureFolder(path);
      const file = await this.app.vault.create(path, note.content);
      const leaf = this.app.workspace.getLeaf(false);
      await leaf.openFile(file, { state: { mode: "source" } });
      const editor = leaf.view && leaf.view.editor;
      if (editor) {
        editor.focus();
        editor.setCursor({ line: editor.lastLine(), ch: 0 });
      }
      new obsidian.Notice(`New draft: ${path}. Set "draft" to false when it is ready to be listed.`, 8000);
      return [];
    }).open();
  }

  async ensureFolder(path) {
    const parts = path.split("/").slice(0, -1);
    for (let i = 1; i <= parts.length; i++) {
      const dir = parts.slice(0, i).join("/");
      if (dir && !this.app.vault.getAbstractFileByPath(dir)) await this.app.vault.createFolder(dir);
    }
  }

  // Every post on the server the vault does not have yet, as a note in the
  // news folder, with its images. A note the vault has is never overwritten.
  async importPosts() {
    if (this.importing) return new obsidian.Notice("Already importing.");
    this.importing = true;
    const progress = new obsidian.Notice("Fetching the posts…", 0);
    try {
      const api = await this.api();
      const entries = [];
      for (const item of await api.list()) {
        const post = await api.get(item.slug);
        entries.push({ slug: item.slug, markdown: core.markdownOf(post), images: core.imagesOf(post, { site: this.settings.site, slug: item.slug }) });
      }
      // the posts the vault has, by key: each news note's (its folder names its site)
      const inVault = new Set(this.app.vault.getMarkdownFiles().filter((f) => this.isNews(f) && this.frontmatterOf(f).slug).map((f) => this.slugFor(f)));
      for (const [path, slug] of Object.entries(this.settings.published)) if (this.app.vault.getAbstractFileByPath(path)) inVault.add(slug);
      const plan = core.planImport(entries, {
        folder: this.folder(),
        existing: (slug, path) => inVault.has(slug) || !!this.app.vault.getAbstractFileByPath(path),
        parse: obsidian.parseYaml,
        dump: obsidian.stringifyYaml
      });
      let done = 0;
      for (const note of plan.create) {
        progress.setMessage(`Importing ${note.slug} (${++done}/${plan.create.length})…`);
        for (const image of note.images) {
          if (this.app.vault.getAbstractFileByPath(image.path)) continue;
          const response = await obsidian.requestUrl({ url: image.url, throw: false });
          if (response.status !== 200) throw new NewsError(`could not download ${image.url}: HTTP ${response.status}`);
          await this.ensureFolder(image.path);
          await this.app.vault.createBinary(image.path, response.arrayBuffer);
        }
        await this.ensureFolder(note.path);
        const file = await this.app.vault.create(note.path, note.content);
        this.settings.published[file.path] = note.slug;
      }
      await this.saveData(this.settings);
      progress.hide();
      const lines = plan.create.length ? [`Imported ${plan.create.length} post${plan.create.length === 1 ? "" : "s"}:`, ...plan.create.map((n) => `• ${n.path}`)] : ["Nothing new to import."];
      if (plan.skipped.length) lines.push(`${plan.skipped.length} already in the vault and left alone.`);
      new obsidian.Notice(lines.join("\n"), 10000);
    } catch (error) {
      progress.hide();
      new obsidian.Notice(`Import stopped.\n${error.message}`, 15000);
      if (!(error instanceof NewsError)) console.error("tinyactors-news", error);
    } finally {
      this.importing = false;
    }
  }

  // -- images ------------------------------------------------------------------------

  // An image for this note, of `types` (pictures, or drawings too): one in
  // the vault, or one from the device, saved where Obsidian's "Default
  // location for new attachments" says.
  pickImage(note, types) {
    return new Promise((resolve) => {
      new ImageSourceModal(this.app, {
        fromDevice: () => this.imageFromDevice(note, types).then(resolve),
        fromVault: () => new ImagePicker(this.app, this.vaultImages(types), resolve).open()
      }).open();
    });
  }

  vaultImages(types) {
    return this.app.vault.getFiles().filter((f) => types[f.extension.toLowerCase()]).sort((a, b) => b.stat.mtime - a.stat.mtime);
  }

  imageFromDevice(note, types) {
    return new Promise((resolve) => {
      const input = document.createElement("input");
      input.type = "file";
      input.accept = [...new Set(Object.values(types))].join(",");
      input.addEventListener("change", async () => {
        const picked = input.files && input.files[0];
        input.remove();
        if (!picked) return resolve(null);
        const ext = (picked.name.split(".").pop() || "").toLowerCase();
        if (!types[ext]) {
          new obsidian.Notice(`"${picked.name}" is not ${types === PICTURE_TYPES ? "a picture the site shows (png, jpeg or webp)" : "an image the site shows (png, jpeg, webp or svg)"}.`, 12000);
          return resolve(null);
        }
        const path = await this.app.fileManager.getAvailablePathForAttachment(picked.name, note.path);
        await this.ensureFolder(path);
        resolve(await this.app.vault.createBinary(path, await picked.arrayBuffer()));
      });
      input.style.display = "none";
      document.body.appendChild(input);
      input.click();
    });
  }

  async insertImage(editor, note) {
    if (!note) return;
    const file = await this.pickImage(note, IMAGE_TYPES);
    if (!file) return;
    const alt = await askText(this.app, {
      title: "Describe the image",
      description: "For readers who cannot see it. A post's every image needs one.",
      action: "Insert"
    });
    if (!alt) return;
    const link = this.app.metadataCache.fileToLinktext(file, note.path, false);
    const cursor = editor.getCursor();
    const line = editor.getLine(cursor.line);
    // An image is a figure of its own on the site: on lines of its own here.
    const block = `${line.trim() ? "\n\n" : ""}![[${link}|${alt}]]\n`;
    editor.replaceRange(block, { line: cursor.line, ch: line.length });
  }

  async setShareImage(note) {
    const file = await this.pickImage(note, PICTURE_TYPES);
    if (!file) return;
    await this.app.fileManager.processFrontMatter(note, (front) => {
      front.share_image = `[[${file.path}]]`;
    });
    new obsidian.Notice(`Share image set to ${file.name}.`);
  }

  // The mood image: drawn behind the post on the site, the post on paper above it.
  async setMoodImage(note) {
    const file = await this.pickImage(note, PICTURE_TYPES);
    if (!file) return;
    await this.app.fileManager.processFrontMatter(note, (front) => {
      front.mood_image = `[[${file.path}]]`;
    });
    new obsidian.Notice(`Mood image set to ${file.name}.`);
  }

  // -- the plugin's own files ----------------------------------------------------------

  // A device that got the plugin through Obsidian Sync has main.js,
  // manifest.json, styles.css and data.json, and nothing else of its folder:
  // it fetches the server's latest release whole, checks every file against
  // its hash, and reloads if that brought different code.
  async completeFromServer() {
    const dir = this.manifest.dir;
    const adapter = this.app.vault.adapter;
    const missing = [];
    for (const name of RUNS_ON) if (!(await adapter.exists(`${dir}/${name}`))) missing.push(name);
    if (!missing.length) return false;
    const notice = new obsidian.Notice("tinyactors news: fetching the files it runs on…", 0);
    try {
      const get = async (path) => {
        const response = await obsidian.requestUrl({ url: `${this.base()}/obsidian${path}`, throw: false });
        if (response.status !== 200) throw new Error(`${path}: HTTP ${response.status}`);
        return response;
      };
      const release = (await get("/latest.json")).json;
      const digest = async (buffer) => Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", buffer)), (b) => b.toString(16).padStart(2, "0")).join("");
      let codeChanged = false;
      const names = Object.keys(release.files).sort((a, b) => (a === "main.js") - (b === "main.js"));
      for (const name of names) {
        const expected = release.files[name].sha256;
        const path = `${dir}/${name}`;
        if ((await adapter.exists(path)) && (await digest(await adapter.readBinary(path))) === expected) continue;
        const buffer = (await get(`/files/${expected}`)).arrayBuffer;
        if ((await digest(buffer)) !== expected) throw new Error(`${name} did not match its hash`);
        await adapter.writeBinary(path, buffer);
        if (name === "main.js") codeChanged = true;
      }
      await adapter.write(`${dir}/release.json`, JSON.stringify(release, null, 2) + "\n");
      notice.hide();
      if (codeChanged) {
        this.reload();
        return true;
      }
      return false;
    } catch (error) {
      notice.hide();
      throw error;
    }
  }

  async startUpdates() {
    const dir = this.manifest.dir;
    const adapter = this.app.vault.adapter;
    const at = (path) => (path === "." ? dir : `${dir}/${path.replace(/^\.\//, "")}`);
    const get = async (path) => {
      const response = await obsidian.requestUrl({ url: `${this.base()}/obsidian${path}`, throw: false });
      if (response.status !== 200) throw new Error(`HTTP ${response.status}`);
      return response;
    };
    await tinyactors.init(await this.wasm());
    this.updater = await startUpdater({
      chart: await this.chart("updater.scxml"),
      settings: this.settings.updates,
      server: new URL(this.base()).host,
      folder: {
        read: async (path) => ((await adapter.exists(at(path))) ? new Uint8Array(await adapter.readBinary(at(path))) : null),
        write: async (path, bytes) => {
          const parts = at(path).split("/").slice(0, -1);
          for (let i = 1; i <= parts.length; i++) {
            const folder = parts.slice(0, i).join("/");
            if (folder && !(await adapter.exists(folder))) await adapter.mkdir(folder);
          }
          await adapter.writeBinary(at(path), bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
        },
        list: async (path) => {
          const listed = await adapter.list(at(path));
          return [...listed.folders, ...listed.files].map((p) => p.split("/").pop());
        },
        remove: (path) => adapter.rmdir(at(path), true)
      },
      site: {
        latest: async () => (await get("/latest.json")).json,
        file: async (sha256) => new Uint8Array((await get(`/files/${sha256}`)).arrayBuffer)
      },
      plugin: {
        quiet: () => this.inFlight.size === 0,
        loadCharts: async (charts) => {
          for (const [name, text] of Object.entries(charts)) {
            if (name === "publication.scxml") (await this.publications()).loadChart(text);
            // login.scxml, updater.scxml: their actors live as long as the
            // plugin; checked now, they run from the next start.
            else tinyactors.compileCharts([{ name, text }], { warningsAsErrors: true }).close();
          }
        },
        reload: () => this.reload(),
        remember: async ({ skip }) => {
          this.settings.updates.skip = skip;
          await this.saveData(this.settings);
        },
        report: (status) => this.updateReported(status)
      }
    });
  }

  // Unloaded and loaded again by Obsidian, from the files now on disk. The
  // plugin manager is not a documented API; without it, the new version
  // runs from the next start, and the updater says so.
  reload() {
    const plugins = this.app.plugins;
    if (!plugins || typeof plugins.disablePlugin !== "function") return;
    const id = this.manifest.id;
    setTimeout(async () => {
      await plugins.disablePlugin(id);
      await plugins.enablePlugin(id);
    }, 0);
  }

  updateReported(status) {
    this.updateStatus = status;
    if (status.state === "updated") new obsidian.Notice(`tinyactors news updated to ${status.message}${status.reloaded ? "; reloading" : ""}.`, 8000);
    if (status.state === "failed") new obsidian.Notice(`tinyactors news: update not installed.\n${status.message}`, 10000);
    if (status.state === "restart") new obsidian.Notice(`tinyactors news updated: ${status.message}.`, 10000);
    if (this.settingsTab && this.settingsTab.containerEl.isShown()) this.settingsTab.display();
  }

  async goBack() {
    if (!this.updater) return new obsidian.Notice("The updater is not running.");
    const current = this.updater.installed.version;
    const kept = (await this.updater.kept()).sort((a, b) => String(b.date).localeCompare(String(a.date)));
    const here = kept.find((r) => r.version === current);
    const previous = kept.find((r) => r.version !== current && (!here || String(r.date) < String(here.date)));
    if (!previous) return new obsidian.Notice("There is no earlier version kept on this device.");
    new obsidian.Notice(`Going back to ${previous.version} (${previous.message || "no message"})…`);
    this.updater.switchTo(previous.version);
  }
}

// The share preview's card: the one a chat or a social site draws for the
// post's link.
function drawCard(parent, preview) {
  const box = parent.createDiv({ cls: "tinyactors-news-share__card" });
  const image = preview.image && (preview.image.url || preview.image);
  if (typeof image === "string") box.createEl("img", { cls: "tinyactors-news-share__image", attr: { src: image, alt: "" } });
  const words = box.createDiv({ cls: "tinyactors-news-share__words" });
  if (preview.url) words.createDiv({ cls: "tinyactors-news-share__domain", text: preview.url.replace(/^https?:\/\//, "") });
  words.createDiv({ cls: "tinyactors-news-share__title", text: preview.title || "(no title)" });
  words.createDiv({ cls: "tinyactors-news-share__description", text: preview.description || "(no description)" });
}

// The images of prepare()'s a save as you type sends first: those the
// server's post does not hold by that name and size. With no post read,
// every one (the server keeps an image by its hash: sending it again
// changes nothing).
function imagesToSend(images, post) {
  const held = new Map(((post && post.images) || []).map((image) => [image.name, image.size]));
  return (images || []).filter((image) => !(held.has(image.name) && image.size !== null && image.size !== undefined && held.get(image.name) === image.size));
}

const NEWS_PANEL = "tinyactors-news-panel";
// How often the panel reads a post's state while the server builds it.
const POLL_MS = 8000;

// The news panel: the open news note's post as the server reports it, its
// publication from here as the actor reports it, the last problems (each a
// row that opens the note at its line), the share preview, and buttons for
// the commands. It decides nothing: the model is ./panel.js's, the
// publishing the actors'.
class NewsPanelView extends obsidian.ItemView {
  constructor(leaf, plugin) {
    super(leaf);
    this.plugin = plugin;
    this.file = null;
    this.server = null; // {post} | {missing} | {error} | null
    this.preview = null;
    this.previewError = null;
    this.lines = null;
    this.poll = null;
    this.draft = null; // the last save as you type that did not go through
    this.saving = null; // the save as you type running now: a Promise
    this.saveAgain = false; // the note changed while it ran: save once more
    this.uploading = null; // the image that save is sending: {name, index, count, bytes}
    this.settling = false; // a publication ran and the post was not read again since
    this.noteChanged = obsidian.debounce(() => this.load(), 1000, true);
    // As you type, the draft is saved to the server (saved, never
    // published) a moment after the last change, and its answer shown.
    this.autosave = obsidian.debounce(() => this.saveDraft(), 1500, true);
  }

  getViewType() {
    return NEWS_PANEL;
  }

  getDisplayText() {
    return "tinyactors news";
  }

  getIcon() {
    return "newspaper";
  }

  async onOpen() {
    this.contentEl.addClass("tinyactors-news-panel");
    this.registerEvent(this.app.workspace.on("active-leaf-change", () => this.followActive()));
    this.registerEvent(this.app.workspace.on("file-open", () => this.followActive()));
    this.registerEvent(this.app.metadataCache.on("changed", (file) => {
      if (!this.file || file.path !== this.file.path) return;
      this.noteChanged();
      this.autosave();
    }));
    this.registerEvent(this.app.vault.on("rename", (file, old) => {
      if (this.file && old === this.file.path) this.follow(file);
    }));
    // One listener for every button and row the panel draws, however often.
    this.registerDomEvent(this.contentEl, "click", (event) => {
      const target = event.target instanceof Element ? event.target.closest("[data-action]") : null;
      if (!target) return;
      event.preventDefault(); // a link opens once, from act()
      this.act(target.getAttribute("data-action"), target);
    });
    this.registerDomEvent(this.contentEl, "keydown", (event) => {
      if (event.key !== "Enter" && event.key !== " ") return;
      const target = event.target instanceof Element ? event.target.closest("[data-action]") : null;
      if (!target || target.tagName === "BUTTON") return;
      event.preventDefault();
      this.act(target.getAttribute("data-action"), target);
    });
    this.followActive();
  }

  async onClose() {
    this.stopPolling();
  }

  // The panel follows the note open in the editor; a sidebar or a file that
  // is not a note leaves it on the last one.
  followActive() {
    const active = this.app.workspace.getActiveFile();
    if (active && active.extension === "md" && (!this.file || active.path !== this.file.path)) this.follow(active);
    else if (!this.file) this.draw();
  }

  follow(file) {
    this.file = file;
    this.draft = null;
    this.settling = false;
    this.server = null;
    this.preview = null;
    this.previewError = null;
    this.lines = null;
    this.stopPolling();
    this.load({ server: true });
  }

  // From the plugin: something about `path` changed (null: every note).
  changed(path, what = {}) {
    if (path && (!this.file || this.file.path !== path)) return;
    this.load(what);
  }

  // Reads what the model needs, then draws: the note's line map always, the
  // server's post and the preview when asked.
  async load({ server = false, preview = false } = {}) {
    const file = this.file;
    const plugin = this.plugin;
    this.draw();
    if (!file || !plugin.isNews(file)) return;
    try {
      this.lines = (await plugin.prepareFresh(file)).lines;
    } catch (_) {
      this.lines = null; // the note's own problems: Publish says them
    }
    if (this.file !== file) return;
    if ((server || !this.server) && plugin.signedIn()) {
      const flying = plugin.inFlight.has(file.path);
      const answer = await this.ask(file);
      if (this.file !== file) return;
      this.server = answer;
      if (!flying && !plugin.inFlight.has(file.path)) this.settling = false;
    }
    if (preview && this.server && this.server.post) await this.refreshPreview(false);
    if (this.file !== file) return;
    this.draw();
  }

  async ask(file) {
    try {
      return { post: await (await this.plugin.api()).get(this.plugin.slugFor(file)) };
    } catch (error) {
      if (error.status === 404) return { missing: true };
      return { error: error.message };
    }
  }

  // The note as it is now, saved as the server's draft: its images first,
  // those the server does not hold (one at a time, each shown as it goes),
  // then the Markdown; its revision, its problems and its share preview
  // come back. Not while a publication of it is on its way or the server
  // builds it: that draft is the one sent. One save at a time: a change
  // while one runs saves once more after it.
  saveDraft() {
    if (this.saving) {
      this.saveAgain = true;
      return this.saving;
    }
    this.saving = (async () => {
      try {
        do {
          this.saveAgain = false;
          await this.saveOnce();
        } while (this.saveAgain);
      } finally {
        this.saving = null;
        if (this.uploading) {
          this.uploading = null;
          this.draw();
        }
      }
    })();
    return this.saving;
  }

  // Whether a save as you type must stay out of the way now.
  saveBlocked(file) {
    const plugin = this.plugin;
    const state = this.server && this.server.post && this.server.post.state;
    return this.file !== file || !plugin.isNews(file) || !plugin.signedIn() || plugin.inFlight.has(file.path) ||
      state === "publishing" || state === "unpublishing";
  }

  async saveOnce() {
    const file = this.file;
    const plugin = this.plugin;
    if (!file || this.saveBlocked(file)) return;
    let prepared;
    try {
      prepared = await plugin.prepareFresh(file);
    } catch (error) {
      if (this.file !== file) return;
      this.draft = error instanceof NewsError ? { problems: error.message.split("\n") } : { error: error.message };
      return this.draw();
    }
    try {
      const api = await plugin.api();
      const missing = imagesToSend(prepared.images, this.server && this.server.post);
      for (const [i, image] of missing.entries()) {
        if (this.saveBlocked(file)) return;
        const uploading = (this.uploading = { name: image.name, index: i + 1, count: missing.length, bytes: image.size });
        this.draw();
        try {
          await api.image(prepared.slug, image, await plugin.readImage(image), {
            // each piece the server took moves the bar
            onProgress: (sent, total) => {
              if (this.uploading !== uploading) return;
              Object.assign(uploading, { sent, total });
              this.draw();
            }
          });
        } catch (error) {
          throw new NewsError(`could not upload ${image.name}: ${error.message}`);
        }
      }
      this.uploading = null;
      if (this.saveBlocked(file)) return this.draw();
      const answer = await api.save(prepared.slug, prepared.markdown);
      if (this.file !== file) return;
      this.server = { post: answer };
      this.preview = (answer && answer.preview) || null;
      this.previewError = null;
      this.lines = prepared.lines;
      this.draft = null;
      if (!plugin.inFlight.has(file.path)) this.settling = false;
    } catch (error) {
      this.uploading = null;
      if (this.file !== file) return;
      this.draft = { error: error.message };
    }
    this.draw();
  }

  async refreshPreview(draw = true) {
    const file = this.file;
    try {
      const preview = await (await this.plugin.api()).preview(this.plugin.slugFor(file));
      if (this.file !== file) return;
      this.preview = preview;
      this.previewError = null;
    } catch (error) {
      if (this.file !== file) return;
      this.previewError = error.status === 404 ? "not on the server yet" : error.message;
    }
    if (draw) this.draw();
  }

  model() {
    const plugin = this.plugin;
    const file = this.file;
    const path = file && file.path;
    return panel.panelModel({
      file: file && { path, name: file.basename },
      isNews: !!file && plugin.isNews(file),
      folder: plugin.folder(),
      signedIn: !!plugin.signedIn(),
      slug: file ? plugin.slugFor(file) : null,
      site: plugin.settings.site,
      server: this.server,
      local: (path && plugin.inFlight.get(path)) || null,
      last: (path && plugin.last.get(path)) || null,
      lines: this.lines,
      preview: this.preview,
      draft: this.draft,
      uploading: this.uploading,
      settling: this.settling
    });
  }

  // While the server builds, its state is read every few seconds, until it
  // settles or the panel closes (registerInterval clears it then).
  schedulePoll(poll) {
    if (poll && !this.poll) {
      this.poll = window.setInterval(() => this.load({ server: true }), POLL_MS);
      this.registerInterval(this.poll);
    } else if (!poll && this.poll) {
      this.stopPolling();
      this.refreshPreview();
    }
  }

  stopPolling() {
    if (this.poll) window.clearInterval(this.poll);
    this.poll = null;
  }

  act(action, element) {
    const plugin = this.plugin;
    const file = this.file;
    if (action === "sign-in") return plugin.signIn();
    if (!file) return;
    if (action === "publish") return plugin.publishNote(file);
    if (action === "cancel") return plugin.cancelPublishing(file);
    if (action === "unpublish") return plugin.confirmUnpublish(file);
    if (action === "preview") return this.refreshPreview();
    if (action === "reload") return this.load({ server: true });
    if (action === "open-site") return window.open(element.getAttribute("data-url"));
    if (action === "line") return plugin.openAtLine(file, Number(element.getAttribute("data-line")));
  }

  draw() {
    // A publication of this note hides the server's "not uploaded" until
    // the post is read again after it.
    if (this.file && this.plugin.inFlight.has(this.file.path)) this.settling = true;
    const model = this.model();
    const root = this.contentEl;
    root.empty();
    if (model.kind === "empty") {
      root.createDiv({ cls: "tinyactors-news-muted", text: model.message });
      this.schedulePoll(false);
      return;
    }
    const button = (parent, text, action, cta = false) =>
      parent.createEl("button", { text, cls: cta ? "mod-cta" : "", attr: { "data-action": action } });

    const head = root.createDiv({ cls: "tinyactors-news-panel__head" });
    head.createDiv({ cls: "tinyactors-news-panel__title", text: model.title });
    head.createDiv({ cls: "tinyactors-news-muted", text: core.postURL(model.slug, this.plugin.settings.site).replace(/^https:\/\//, "") });

    const states = root.createDiv({ cls: "tinyactors-news-panel__states" });
    const row = (label, text, cls) => {
      const line = states.createDiv({ cls: "tinyactors-news-panel__state" });
      line.createSpan({ cls: "tinyactors-news-muted", text: `${label} ` });
      line.createSpan({ cls, text });
    };
    row("Server:", model.server.label, `tinyactors-news-panel__server is-${model.server.state || "unknown"}${model.server.error ? " is-error" : ""}`);
    // An image on its way: a bar under its step, moved by each piece the server took.
    const bar = (progress) => {
      if (!progress) return;
      const box = states.createDiv({ cls: "tinyactors-news-panel__upload" });
      box.createEl("progress", { cls: "tinyactors-news-panel__bar",
        attr: { max: String(progress.max), value: String(progress.value), "aria-label": progress.text,
                "aria-valuemin": "0", "aria-valuemax": String(progress.max), "aria-valuenow": String(progress.value) } });
      box.createDiv({ cls: "tinyactors-news-muted tinyactors-news-panel__upload-text", text: progress.text });
    };
    if (model.local) {
      row("Here:", model.local.label, model.local.retrying ? "tinyactors-news-panel__retrying" : "");
      bar(model.local.progress);
    } else if (model.outcome && model.outcome.outcome === "cancelled") row("Here:", "stopped; the post on the site is as it was", "");
    else if (model.outcome && model.outcome.outcome === "stopped-watching") row("Here:", "stopped watching; the post may still go live", "");

    if (model.saving) {
      row("Draft:", model.saving, "");
      bar(model.savingProgress);
    } else if (model.saveError) row("Draft:", `not saved: ${model.saveError}`, "tinyactors-news-panel__server is-error");

    if (model.link) {
      const link = states.createDiv({ cls: "tinyactors-news-panel__state" });
      link.createEl("a", { text: model.link, href: model.link, cls: "tinyactors-news-panel__link", attr: { "data-action": "open-site", "data-url": model.link } });
    }

    const actions = root.createDiv({ cls: "tinyactors-news-panel__actions" });
    if (model.actions.signIn) button(actions, "Sign in", "sign-in", true);
    if (model.actions.publish) button(actions, "Publish", "publish", true);
    if (model.actions.cancel) button(actions, "Stop", "cancel");
    if (model.actions.unpublish) button(actions, "Unpublish", "unpublish");
    if (model.signedIn && !model.poll) button(actions, "Reload", "reload");

    if (model.problems.length) {
      root.createEl("h6", { cls: "tinyactors-news-panel__heading", text: `${model.problems.length} problem${model.problems.length === 1 ? "" : "s"}` });
      const list = root.createDiv({ cls: "tinyactors-news-panel__problems" });
      for (const problem of model.problems) {
        if (problem.line) {
          const item = list.createDiv({ cls: "tinyactors-news-panel__problem is-line",
            attr: { "data-action": "line", "data-line": String(problem.line), role: "button", tabindex: "0" } });
          item.createSpan({ cls: "tinyactors-news-panel__line", text: `line ${problem.line}: ` });
          item.createSpan({ text: problem.message });
        } else list.createDiv({ cls: "tinyactors-news-panel__problem", text: problem.message });
      }
    }

    if (model.signedIn && (model.preview || this.previewError || model.actions.preview)) {
      const heading = root.createDiv({ cls: "tinyactors-news-panel__heading-row" });
      heading.createEl("h6", { cls: "tinyactors-news-panel__heading", text: "Share preview" });
      if (model.actions.preview) button(heading, "Refresh", "preview");
      if (this.previewError) root.createDiv({ cls: "tinyactors-news-muted", text: `No preview: ${this.previewError}` });
      if (model.preview) {
        drawCard(root, model.preview);
        const fix = model.preview.fix || [];
        if (fix.length) {
          const list = root.createEl("ul", { cls: "tinyactors-news-share__warnings" });
          for (const line of fix) list.createEl("li", { text: String(line) });
        } else root.createDiv({ cls: "tinyactors-news-share__ok", text: "Ready to share." });
      }
    }
    this.schedulePoll(model.poll);
  }
}

// Title and description. `onSubmit` answers problems (an array), a
// question to confirm ({ confirm }), or nothing when the note is made.
class NewPostModal extends obsidian.Modal {
  constructor(app, onSubmit) {
    super(app);
    this.setTitle("New news post");
    const entered = { title: "", description: "" };
    const problemsEl = this.contentEl.createDiv({ cls: "tinyactors-news-problems" });
    let create;
    const field = (name, desc, key, area) => {
      const setting = new obsidian.Setting(this.contentEl).setName(name).setDesc(desc);
      (area ? setting.addTextArea.bind(setting) : setting.addText.bind(setting))((c) => {
        c.onChange((v) => {
          entered[key] = v;
          if (key === "title" && entered.confirmedReplace) {
            entered.confirmedReplace = false;
            create.setButtonText("Create");
            problemsEl.empty();
          }
        });
        c.inputEl.style.width = "100%";
        if (key === "title") this.titleInput = c.inputEl;
      });
      setting.settingEl.addClass("tinyactors-news-stacked");
    };
    field("Title", "Also the note's name and, as a slug, the post's address.", "title", false);
    field("Description", "A sentence or two: the news list, the feed and the share card show it.", "description", true);
    const submit = async () => {
      problemsEl.empty();
      const answer = await onSubmit(entered);
      if (answer && answer.confirm) {
        problemsEl.createDiv({ text: answer.confirm });
        create.setButtonText("Create anyway");
        entered.confirmedReplace = true;
        return;
      }
      if (answer && answer.length) {
        for (const problem of answer) problemsEl.createDiv({ text: problem });
        return;
      }
      this.close();
    };
    new obsidian.Setting(this.contentEl)
      .addButton((b) => b.setButtonText("Cancel").onClick(() => this.close()))
      .addButton((b) => {
        create = b;
        b.setButtonText("Create").setCta().onClick(submit);
      });
  }

  onOpen() {
    if (this.titleInput) this.titleInput.focus();
  }
}

class ImageSourceModal extends obsidian.Modal {
  constructor(app, { fromDevice, fromVault }) {
    super(app);
    this.setTitle("Add an image");
    new obsidian.Setting(this.contentEl)
      .setName("From this device")
      .setDesc("A photo or a file, saved where Obsidian saves attachments.")
      .addButton((b) => b.setButtonText("Choose…").setCta().onClick(() => {
        this.close();
        fromDevice();
      }));
    new obsidian.Setting(this.contentEl)
      .setName("From the vault")
      .setDesc("An image already in this vault.")
      .addButton((b) => b.setButtonText("Browse…").onClick(() => {
        this.close();
        fromVault();
      }));
  }
}

class ImagePicker extends obsidian.FuzzySuggestModal {
  constructor(app, files, onChoose) {
    super(app);
    this.files = files;
    this.onChoose = onChoose;
    this.setPlaceholder("Find an image…");
  }
  getItems() {
    return this.files;
  }
  getItemText(file) {
    return file.path;
  }
  onChooseItem(file) {
    this.onChoose(file);
  }
}

// One line of text, or null if the dialog was dismissed.
function askText(app, { title, description, value = "", action }) {
  return new Promise((resolve) => {
    const modal = new obsidian.Modal(app);
    let answer = value;
    let settled = false;
    const finish = (result) => {
      if (settled) return;
      settled = true;
      resolve(result);
    };
    modal.setTitle(title);
    modal.contentEl.createEl("p", { text: description, cls: "tinyactors-news-muted" });
    new obsidian.Setting(modal.contentEl).addText((text) => {
      text.setValue(value).onChange((v) => (answer = v));
      text.inputEl.style.width = "100%";
      text.inputEl.addEventListener("keydown", (event) => {
        if (event.key === "Enter") {
          event.preventDefault();
          finish(answer.trim());
          modal.close();
        }
      });
      setTimeout(() => text.inputEl.focus(), 0);
    });
    new obsidian.Setting(modal.contentEl).addButton((b) => b.setButtonText(action).setCta().onClick(() => {
      finish(answer.trim());
      modal.close();
    }));
    modal.onClose = () => finish(null);
    modal.open();
  });
}

class ConfirmModal extends obsidian.Modal {
  constructor(app, { title, body, action, onConfirm }) {
    super(app);
    this.setTitle(title);
    this.contentEl.createEl("p", { text: body });
    new obsidian.Setting(this.contentEl)
      .addButton((b) => b.setButtonText("Cancel").onClick(() => this.close()))
      .addButton((b) => b.setButtonText(action).setWarning().onClick(() => {
        this.close();
        onConfirm();
      }));
  }
}

class NewsSettings extends obsidian.PluginSettingTab {
  constructor(app, plugin) {
    super(app, plugin);
    this.plugin = plugin;
  }

  display() {
    const { containerEl } = this;
    const plugin = this.plugin;
    const settings = plugin.settings;
    const save = () => plugin.saveData(settings);
    containerEl.empty();

    // Who is signed in.
    const status = plugin.loginStatus || { state: "starting" };
    const account = new obsidian.Setting(containerEl).setName("Signed in");
    if (status.state === "signed-in") {
      account.setDesc(`As ${status.login || settings.account.login || "(not known yet)"} on GitHub${status.maintainerOf ? `, maintainer of ${status.maintainerOf.length} repositor${status.maintainerOf.length === 1 ? "y" : "ies"}` : ""}. The tokens are in Obsidian's secret storage and this device's app storage, not in the vault.`);
      account.addButton((b) => b.setButtonText("Sign out").onClick(() => plugin.logins().then((l) => l.signOut())));
    } else if (status.state === "signing-in") {
      account.setDesc("Finish signing in with GitHub in the browser.");
      account.addButton((b) => b.setButtonText("Start again").onClick(() => plugin.signIn()));
    } else {
      account.setDesc(`Not signed in.${status.message ? ` ${status.message}.` : ""} Publishing needs a GitHub account that maintains tinyactors-dev/tinyactors.`);
      account.addButton((b) => b.setButtonText("Sign in").setCta().onClick(() => plugin.signIn()));
    }

    const text = (name, desc, key, normalize) =>
      new obsidian.Setting(containerEl).setName(name).setDesc(desc).addText((t) =>
        t.setPlaceholder(DEFAULTS[key]).setValue(settings[key]).onChange(async (value) => {
          settings[key] = normalize(value) || DEFAULTS[key];
          await save();
        }));
    text("News folder", "New posts are created here, imports land here, and links between notes in it become links between posts.", "newsFolder",
      (v) => v.trim().replace(/^\/+|\/+$/g, ""));
    text("Site", "Where posts are read.", "site", (v) => v.trim());
    text("Server", "tinyactors-support: the news API, signing in and this plugin's updates. Restart Obsidian after changing it.", "server", (v) => v.trim());

    this.displayUpdates(containerEl);
  }

  // This plugin's own versions: the installed one, the others kept, and the way back to them.
  displayUpdates(containerEl) {
    const plugin = this.plugin;
    const updater = plugin.updater;
    containerEl.createEl("h3", { text: "This plugin" });
    const status = plugin.updateStatus;
    const current = updater ? updater.installed.version : "";
    new obsidian.Setting(containerEl)
      .setName("Update automatically")
      .setDesc(`Installed: ${current || "unknown"}.` +
        (status && status.state !== "checking" ? ` Last check: ${status.state}${status.message ? `, ${status.message}` : ""}.` : "") +
        (plugin.settings.updates.skip ? ` Staying away from ${plugin.settings.updates.skip}, the version gone back from.` : ""))
      .addToggle((toggle) => toggle.setValue(plugin.settings.updates.auto).onChange(async (value) => {
        plugin.settings.updates.auto = value;
        await plugin.saveData(plugin.settings);
        if (updater) updater.setAuto(value);
      }))
      .addButton((button) => button.setButtonText("Check now").onClick(() => (updater ? updater.check(true) : new obsidian.Notice("The updater is not running."))));
    if (!updater) return;
    updater.kept().then((kept) => {
      for (const release of kept.sort((a, b) => String(b.date).localeCompare(String(a.date)))) {
        const setting = new obsidian.Setting(containerEl)
          .setName(`${release.version}${release.version === current ? " (installed)" : ""}`)
          .setDesc(`${release.message || "no message"} · ${String(release.date || "").slice(0, 10)} · ${release.commit || ""}`);
        if (release.version !== current)
          setting.addButton((button) => button.setButtonText("Switch to this version").onClick(() => {
            new obsidian.Notice(`Switching to ${release.version}…`);
            updater.switchTo(release.version);
          }));
      }
    });
  }
}

module.exports = NewsPlugin;
module.exports.default = NewsPlugin;
module.exports.core = core;
module.exports.SLUG = SLUG;
module.exports.NewsPanelView = NewsPanelView;
module.exports.imagesToSend = imagesToSend;
