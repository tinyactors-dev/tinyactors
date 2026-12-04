"use strict";

// tinyactors news rescue: one command that puts back an earlier version of
// "tinyactors news", for when an update broke it so badly that its
// own "go back" (in its settings and command palette) cannot run.
//
// It is the one part of the plugin that never updates itself: nothing here
// may depend on the plugin it rescues. Plain JavaScript, the obsidian module
// and nothing else. It reads the versions the plugin's updater keeps in its
// folder (versions/<version>/, each with a release.json), copies the chosen
// one over the installed files, tells the updater not to install the version
// it left again (until a newer one comes), and reloads the plugin.

const obsidian = require("obsidian");

const PLUGIN = "tinyactors-news";

class Rescue extends obsidian.Plugin {
  async onload() {
    this.addCommand({
      id: "restore",
      name: "Put back an earlier version of tinyactors news",
      callback: () => this.choose()
    });
  }

  get folder() {
    return `${this.app.vault.configDir}/plugins/${PLUGIN}`;
  }

  async release(dir) {
    const adapter = this.app.vault.adapter;
    const path = `${dir}/release.json`;
    if (!(await adapter.exists(path))) return null;
    try {
      return JSON.parse(await adapter.read(path));
    } catch (_) {
      return null;
    }
  }

  async choose() {
    const adapter = this.app.vault.adapter;
    const versions = `${this.folder}/versions`;
    if (!(await adapter.exists(versions))) return new obsidian.Notice("No earlier versions are kept on this device.");
    const installed = await this.release(this.folder);
    const kept = [];
    for (const dir of (await adapter.list(versions)).folders) {
      const release = await this.release(dir);
      if (release && (!installed || release.version !== installed.version)) kept.push({ dir, release });
    }
    if (!kept.length) return new obsidian.Notice("No earlier versions are kept on this device.");
    kept.sort((a, b) => String(b.release.date).localeCompare(String(a.release.date)));
    new Versions(this.app, kept, (choice) => this.restore(choice, installed)).open();
  }

  async restore({ dir, release }, installed) {
    const adapter = this.app.vault.adapter;
    try {
      // Every file before main.js, and the manifest of what is installed last.
      const names = Object.keys(release.files).sort((a, b) => (a === "main.js") - (b === "main.js"));
      for (const name of names) {
        const from = `${dir}/${name}`;
        if (!(await adapter.exists(from))) throw new Error(`${name} is missing from ${dir}`);
        await adapter.writeBinary(`${this.folder}/${name}`, await adapter.readBinary(from));
      }
      await adapter.write(`${this.folder}/release.json`, JSON.stringify(release, null, 2) + "\n");
      // The updater's own setting: stay away from the version left behind.
      const dataPath = `${this.folder}/data.json`;
      const data = (await adapter.exists(dataPath)) ? JSON.parse(await adapter.read(dataPath)) : {};
      data.updates = Object.assign({ auto: true }, data.updates, { skip: installed ? installed.version : null });
      await adapter.write(dataPath, JSON.stringify(data, null, 2));
    } catch (error) {
      return new obsidian.Notice(`Could not put back ${release.version}.\n${error.message}`, 10000);
    }
    const plugins = this.app.plugins;
    if (plugins && typeof plugins.disablePlugin === "function") {
      await plugins.disablePlugin(PLUGIN);
      await plugins.enablePlugin(PLUGIN);
      new obsidian.Notice(`Put back ${release.version}: ${release.message || "no message"}.`, 8000);
    } else {
      new obsidian.Notice(`Put back ${release.version}. Restart Obsidian to use it.`, 10000);
    }
  }
}

class Versions extends obsidian.SuggestModal {
  constructor(app, kept, onChoose) {
    super(app);
    this.kept = kept;
    this.onChoose = onChoose;
    this.setPlaceholder("Which version should tinyactors news go back to?");
  }
  getSuggestions(query) {
    const q = query.toLowerCase();
    return this.kept.filter(({ release }) => `${release.version} ${release.message}`.toLowerCase().includes(q));
  }
  renderSuggestion({ release }, el) {
    el.createEl("div", { text: release.message || release.version });
    el.createEl("small", { text: `${release.version} · ${String(release.date || "").slice(0, 10)} · ${release.commit || ""}` });
  }
  onChooseSuggestion(choice) {
    this.onChoose(choice);
  }
}

module.exports = Rescue;
