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
// This file is the Obsidian wiring: commands, settings, notices, the share
// preview, and the few things only the app can do (read files, resolve
// links, make requests, keep secrets, open the browser).

const obsidian = require("obsidian");
const core = require("./core.js");
const { startPublications } = require("./publications.js");
const { startLogin } = require("./login.js");
const { startUpdater } = require("./updates.js");
const { tinyactors } = require("./actors.js");

const { NewsError, StaleCache, IMAGE_TYPES, SLUG, KINDS } = core;
const PROTOCOL = "tinyactors-news";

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

// The charts and the module a release needs beside main.js.
const RUNS_ON = ["tinyactors.wasm", "publication.scxml", "login.scxml", "updater.scxml", "release.json"];

class NewsPlugin extends obsidian.Plugin {
  async onload() {
    this.settings = Object.assign({}, DEFAULTS, await this.loadData());
    for (const key of ["account", "published", "outbox", "updates"]) this.settings[key] = Object.assign({}, DEFAULTS[key], this.settings[key]);
    this.notices = new Map();
    this.settingsTab = new NewsSettings(this.app, this);
    this.addSettingTab(this.settingsTab);

    // obsidian://tinyactors-news?code=...&state=...: the end of a sign-in,
    // handed over by https://mcp.tinyactors.dev/obsidian/callback.
    this.registerObsidianProtocolHandler(PROTOCOL, (params) => {
      this.logins().then((login) => login.callback(params), (error) => new obsidian.Notice(`Could not finish signing in.\n${error.message}`));
    });

    this.app.workspace.onLayoutReady(async () => {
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

    const commands = [
      ["new-post", "New news post", { callback: () => this.newPost() }],
      ["publish-note", "Publish current note", { checkCallback: (checking) => this.withNote(checking, (file) => this.publishNote(file)) }],
      ["cancel-publishing", "Stop publishing current note", {
        checkCallback: (checking) => this.withNote(checking, (file) => {
          const entry = this.settings.outbox[file.path];
          if (!entry) return new obsidian.Notice("This note is not being published.");
          this.publications().then((p) => p.cancel(entry.slug));
        })
      }],
      ["unpublish-note", "Unpublish current note", { checkCallback: (checking) => this.withNote(checking, (file) => this.confirmUnpublish(file)) }],
      ["open-on-site", "Open current note on the site", { checkCallback: (checking) => this.withNote(checking, (file) => window.open(this.postURL(file))) }],
      ["import-posts", "Import posts from the site", { callback: () => this.importPosts() }],
      ["insert-image", "Insert image", { editorCallback: (editor, view) => this.insertImage(editor, view.file) }],
      ["set-share-image", "Set share image", { checkCallback: (checking) => this.withNote(checking, (file) => this.setShareImage(file)) }],
      ["show-share-preview", "Show share preview", { callback: () => this.showSharePreview() }],
      ["sign-in", "Sign in", { callback: () => this.signIn() }],
      ["sign-out", "Sign out", { callback: () => this.logins().then((login) => login.signOut()) }],
      ["check-for-updates", "Check for a new version of this plugin", { callback: () => (this.updater ? this.updater.check() : new obsidian.Notice("The updater is not running.")) }],
      ["go-back", "Go back to the previous version of this plugin", { callback: () => this.goBack() }]
    ];
    for (const [id, name, how] of commands) this.addCommand({ id, name, ...how });

    this.registerView(SHARE_PREVIEW, (leaf) => new SharePreviewView(leaf, this));
    this.registerEvent(
      this.app.workspace.on("file-menu", (menu, file) => {
        if (!(file instanceof obsidian.TFile) || file.extension !== "md" || !this.isNews(file)) return;
        menu.addItem((item) => item.setTitle("Publish to tinyactors news").setIcon("newspaper").onClick(() => this.publishNote(file)));
      })
    );
  }

  onunload() {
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

  slugFor(file) {
    return core.slugOf(file, this.frontmatterOf(file));
  }

  postURL(file) {
    return `${this.settings.site.replace(/\/+$/, "")}/news/${this.slugFor(file)}/`;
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
        const secrets = this.app.secretStorage;
        return startLogin({
          chart: await this.chart("login.scxml"),
          server: this.settings.server,
          clientID: `${this.base()}/obsidian/client.json`,
          redirectURI: `${this.base()}/obsidian/callback`,
          request: obsidian.requestUrl,
          secrets: { get: (name) => secrets.getSecret(name) || "", set: (name, value) => secrets.setSecret(name, value) },
          remembered: this.settings.account,
          remember: async (account) => {
            this.settings.account = { login: account.login || "", expiresAt: account.expiresAt ?? null };
            await this.saveData(this.settings);
          },
          open: (url) => window.open(url),
          onReport: (report) => this.loginReported(report)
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

  progress(key, event, data) {
    const notice = this.notices.get(key);
    if (!notice) return;
    if (event === "sending") notice.setMessage(`Sending ${data.what}…${data.attempt > 1 ? ` (attempt ${data.attempt})` : ""}`);
    if (event === "waiting") notice.setMessage(`Could not send ${data.what}: ${data.why}.\nTrying again in ${data.seconds}s, or as soon as the device is back online.`);
    if (event === "building") notice.setMessage("The website is being built and deployed with the post…");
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
          slugFor: (target) => this.slugFor(target)
        });
      } catch (error) {
        if (!(error instanceof StaleCache) || attempt >= 8) throw error;
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
    }
  }

  async publishNote(file) {
    if (this.notices.has(file.path)) return new obsidian.Notice("This note is already on its way.");
    const progress = new obsidian.Notice("Preparing…", 0);
    this.notices.set(file.path, progress);
    try {
      this.currentAPI = await this.api();
      if (!this.currentAPI.base || !(await this.logins()).token()) throw new NewsError("not signed in: run \"Sign in\" first");
      const prepared = await this.prepareFresh(file);
      const outcome = await (await this.publications()).publish({
        key: file.path,
        path: file.path,
        slug: prepared.slug,
        prepared,
        readBinary: (image) => this.app.vault.readBinary(image.file)
      });
      progress.hide();
      if (outcome.outcome === "cancelled") return new obsidian.Notice("Publishing stopped. The post on the site is as it was.");
      if (outcome.outcome === "failed")
        return new obsidian.Notice(`Not published: ${outcome.message}.${outcome.problems && outcome.problems.length ? `\n${outcome.problems.join("\n")}` : ""}`, 20000);
      const previous = this.settings.published[file.path];
      this.settings.published[file.path] = prepared.slug;
      await this.saveData(this.settings);
      this.announce(prepared.slug, outcome, previous && previous !== prepared.slug ? previous : null);
    } catch (error) {
      progress.hide();
      new obsidian.Notice(`Not published.\n${error instanceof NewsError ? error.message : `unexpected error: ${error.message}`}`, 15000);
      if (!(error instanceof NewsError)) console.error("tinyactors-news", error);
    } finally {
      this.notices.delete(file.path);
    }
  }

  announce(slug, outcome, renamedFrom) {
    const url = (outcome.post && outcome.post.url) || `${this.settings.site.replace(/\/+$/, "")}/news/${slug}/`;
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
      new obsidian.Notice(`Unpublishing "${slug}": it is gone once the website is deployed.`);
    } catch (error) {
      new obsidian.Notice(error.status === 404 ? `"${slug}" is not on the site.` : `Not unpublished.\n${error.message}`, 15000);
    }
  }

  // -- new posts and imports ------------------------------------------------------

  newPost() {
    new NewPostModal(this.app, async (entered) => {
      const note = core.newPostNote(entered, obsidian.stringifyYaml);
      if (note.problems.length) return note.problems;
      const path = `${this.folder()}/${note.fileName}`;
      if (this.app.vault.getAbstractFileByPath(path)) return [`There is already a note called ${path}.`];
      if (!entered.confirmedReplace) {
        try {
          const existing = await (await this.api()).get(note.slug);
          if (existing) return { confirm: `The server already has a post at /news/${note.slug}/ ("${existing.title || note.slug}"). Publishing this note would replace it.` };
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
      const inVault = new Set(this.app.vault.getMarkdownFiles().map((f) => this.frontmatterOf(f).slug).filter(Boolean).map(String));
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

  // An image for this note: one in the vault, or one from the device, saved
  // where Obsidian's "Default location for new attachments" says.
  pickImage(note) {
    return new Promise((resolve) => {
      new ImageSourceModal(this.app, {
        fromDevice: () => this.imageFromDevice(note).then(resolve),
        fromVault: () => new ImagePicker(this.app, this.vaultImages(), resolve).open()
      }).open();
    });
  }

  vaultImages() {
    return this.app.vault.getFiles().filter((f) => IMAGE_TYPES[f.extension.toLowerCase()]).sort((a, b) => b.stat.mtime - a.stat.mtime);
  }

  imageFromDevice(note) {
    return new Promise((resolve) => {
      const input = document.createElement("input");
      input.type = "file";
      input.accept = [...new Set(Object.values(IMAGE_TYPES))].join(",");
      input.addEventListener("change", async () => {
        const picked = input.files && input.files[0];
        input.remove();
        if (!picked) return resolve(null);
        const ext = (picked.name.split(".").pop() || "").toLowerCase();
        if (!IMAGE_TYPES[ext]) {
          new obsidian.Notice(`"${picked.name}" is not an image the site shows (png, jpeg or webp).`, 12000);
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
    const file = await this.pickImage(note);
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
    const file = await this.pickImage(note);
    if (!file) return;
    await this.app.fileManager.processFrontMatter(note, (front) => {
      front.share_image = `[[${file.path}]]`;
    });
    new obsidian.Notice(`Share image set to ${file.name}.`);
  }

  // -- the share preview -------------------------------------------------------------

  async showSharePreview() {
    let leaf = this.app.workspace.getLeavesOfType(SHARE_PREVIEW)[0];
    if (!leaf) {
      leaf = this.app.workspace.getRightLeaf(false);
      await leaf.setViewState({ type: SHARE_PREVIEW, active: true });
    }
    this.app.workspace.revealLeaf(leaf);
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
        quiet: () => this.notices.size === 0,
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

const SHARE_PREVIEW = "tinyactors-news-share-preview";

// How the open news note's link will look when shared, by the server's own
// rules (GET /api/news/:slug/preview). As you type, the draft is saved to
// the server (PUT /api/news/:slug: never published, only saved) a moment
// after the last keystroke, and its answer's preview shown.
class SharePreviewView extends obsidian.ItemView {
  constructor(leaf, plugin) {
    super(leaf);
    this.plugin = plugin;
    this.schedule = obsidian.debounce(() => this.refresh(true), 1500, true);
  }

  getViewType() {
    return SHARE_PREVIEW;
  }

  getDisplayText() {
    return "Share preview";
  }

  getIcon() {
    return "share-2";
  }

  async onOpen() {
    this.registerEvent(this.app.workspace.on("active-leaf-change", () => this.refresh(false)));
    this.registerEvent(this.app.workspace.on("file-open", () => this.refresh(false)));
    this.registerEvent(this.app.metadataCache.on("changed", (file) => {
      if (this.file && file.path === this.file.path) this.schedule();
    }));
    await this.refresh(false);
  }

  async refresh(save) {
    const active = this.app.workspace.getActiveFile();
    if (active && active.extension === "md") this.file = active;
    const file = this.file;
    const root = this.contentEl;
    const render = (this.renders = (this.renders || 0) + 1);
    const plugin = this.plugin;
    const say = (text, cls = "tinyactors-news-muted") => {
      root.empty();
      root.createDiv({ cls, text });
    };
    if (!file || !plugin.isNews(file)) return say(`Open a note in ${plugin.folder()}/ to see how its link will look when shared.`);
    if (!plugin.signedIn()) return say("Sign in to see the server's preview.");

    let preview, problems = [];
    try {
      const api = await plugin.api();
      if (save) {
        const prepared = await plugin.prepareFresh(file);
        const answer = await api.save(prepared.slug, prepared.markdown);
        preview = answer && answer.preview;
        problems = (answer && answer.problems) || [];
      }
      if (!preview) preview = await api.preview(plugin.slugFor(file));
    } catch (error) {
      if (render !== this.renders) return;
      if (error.status === 404) return say("Not on the server yet: type a little, and the draft is saved and previewed.");
      return say(error instanceof NewsError ? error.message : `Could not preview: ${error.message}`, "tinyactors-news-problems");
    }
    if (render !== this.renders) return; // a newer refresh started meanwhile
    drawPreview(root, preview || {}, problems);
  }
}

// The card a chat or a social site draws for the post's link, and what to fix.
function drawPreview(root, preview, problems) {
  root.empty();
  root.addClass("tinyactors-news-share");
  const box = root.createDiv({ cls: "tinyactors-news-share__card" });
  const image = preview.image && (preview.image.url || preview.image);
  if (typeof image === "string") box.createEl("img", { cls: "tinyactors-news-share__image", attr: { src: image, alt: "" } });
  const words = box.createDiv({ cls: "tinyactors-news-share__words" });
  if (preview.url) words.createDiv({ cls: "tinyactors-news-share__domain", text: preview.url.replace(/^https?:\/\//, "") });
  words.createDiv({ cls: "tinyactors-news-share__title", text: preview.title || "(no title)" });
  words.createDiv({ cls: "tinyactors-news-share__description", text: preview.description || "(no description)" });
  const fix = [...(preview.fix || preview.warnings || []), ...problems.map((p) => (typeof p === "string" ? p : `${p.line ? `line ${p.line}: ` : ""}${p.message}`))];
  if (fix.length) {
    const list = root.createEl("ul", { cls: "tinyactors-news-share__warnings" });
    for (const line of fix) list.createEl("li", { text: typeof line === "string" ? line : line.message || JSON.stringify(line) });
  } else root.createDiv({ cls: "tinyactors-news-share__ok", text: "Ready to share." });
}

// Title, description, kind. `onSubmit` answers problems (an array), a
// question to confirm ({ confirm }), or nothing when the note is made.
class NewPostModal extends obsidian.Modal {
  constructor(app, onSubmit) {
    super(app);
    this.setTitle("New news post");
    const entered = { title: "", description: "", kind: KINDS[0] };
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
    new obsidian.Setting(this.contentEl)
      .setName("Kind")
      .setDesc("An explanation tells why and what; a how-to walks through doing something.")
      .addDropdown((d) => {
        for (const kind of KINDS) d.addOption(kind, kind);
        d.setValue(entered.kind).onChange((v) => (entered.kind = v));
      });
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
      account.setDesc(`As ${status.login || settings.account.login || "(not known yet)"} on GitHub${status.maintainerOf ? `, maintainer of ${status.maintainerOf.length} repositor${status.maintainerOf.length === 1 ? "y" : "ies"}` : ""}. The tokens are in Obsidian's secret storage, not in the vault.`);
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
