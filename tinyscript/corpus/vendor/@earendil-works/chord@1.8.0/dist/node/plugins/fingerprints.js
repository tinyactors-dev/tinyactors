// What the watcher's readers read of the paths it tracks (decision "A base change answers restart needed", D136, D154,
// D172, D179): for a file, each reader's hash of the bytes it got (a facet's build, a discovery's `package.json`), the
// reader's own baseline until it reads again; for a directory, what was last seen of it: missing, not listed yet (no
// descriptor to list it), or listed (its identity and its entries, a link entry with its own inode). No timestamps: an
// apply reads every tracked file and compares its bytes with each reader's hash, and lists every tracked directory and
// compares what it finds with what was seen. A file is tracked while a reader holds it and forgotten with its last
// reader; a directory while held: the map is bounded by what is watched.
import { awaitWithContext } from "../../context/index.js";
/** What a directory not there is seen as. */
export const MISSING = { kind: "missing" };
/** What a directory its listing found no descriptor for is seen as: listed by the next look, its entries all new. */
export const UNLISTED = { kind: "unlisted" };
/** The readers of the tracked paths, and the listings of the tracked directories. */
export class Fingerprints {
    #entries = new Map();
    /** How many paths are tracked. */
    get size() {
        return this.#entries.size;
    }
    /**
     * Holds the file at `path` for `reader`, which got bytes of `hash` (`undefined`: none known, any read differs). A
     * reader that holds it already takes its new hash; the others keep theirs.
     */
    holdFile(path, reader, hash) {
        const entry = this.#entries.get(path);
        if (entry === undefined || entry.kind === "directory") {
            this.#entries.set(path, { kind: "file", reader, hash, readers: undefined });
            return;
        }
        if (entry.readers !== undefined)
            entry.readers.set(reader, hash);
        else if (entry.reader === reader)
            entry.hash = hash;
        else {
            entry.readers = new Map([
                [entry.reader, entry.hash],
                [reader, hash],
            ]);
            entry.reader = undefined;
            entry.hash = undefined;
        }
    }
    /** Lets go of `reader`'s hold of the file at `path`; the file is forgotten with its last reader. */
    releaseFile(path, reader) {
        const entry = this.#entries.get(path);
        if (entry === undefined || entry.kind === "directory")
            return;
        if (entry.readers === undefined) {
            if (entry.reader === reader)
                this.#entries.delete(path);
            return;
        }
        // A reader that does not hold the file changes nothing: a map always holds two readers or more.
        entry.readers.delete(reader);
        if (entry.readers.size > 1)
            return;
        // One reader left: back to fields.
        const [[only, hash]] = entry.readers;
        entry.reader = only;
        entry.hash = hash;
        entry.readers = undefined;
    }
    /** Holds the directory at `path` (once more if held) with `seen`, what was just seen of it. */
    holdDirectory(path, seen) {
        const entry = this.#entries.get(path);
        if (entry?.kind !== "directory") {
            this.#entries.set(path, { kind: "directory", holds: 1, seen });
            return;
        }
        entry.holds++;
        entry.seen = seen;
    }
    /**
     * Holds the directory at `path` once more, keeping what was seen of it (missing when it was not held): a hold that
     * keeps a tree's own directory tracked while it is missing, never replacing what another hold's listing saw.
     */
    anchorDirectory(path) {
        const entry = this.#entries.get(path);
        if (entry?.kind === "directory")
            entry.holds++;
        else
            this.#entries.set(path, { kind: "directory", holds: 1, seen: MISSING });
    }
    /** Lets go of one hold of the directory at `path`; forgotten with its last. */
    releaseDirectory(path) {
        const entry = this.#entries.get(path);
        if (entry?.kind === "directory" && --entry.holds === 0)
            this.#entries.delete(path);
    }
    /** Forgets every path (the watcher's close). */
    clear() {
        this.#entries.clear();
    }
    /**
     * Reads every tracked file (but those `elsewhere` reads: their readers' hashes are given back) and lists every
     * tracked directory through `reads` (at most a few at once), and tells what it found: each file with its readers'
     * hashes (the taker compares), each directory that changed (`DirectoryChange`), each one it could not list. What it
     * saw of the directories becomes what was last seen only through `commit`. Rejects at `context`'s abort, reads still
     * waiting dropped.
     */
    async look(reads, elsewhere, context) {
        const others = new Map();
        const tracked = [];
        for (const [path, entry] of this.#entries) {
            if (entry.kind === "file" && elsewhere(path))
                others.set(path, hashesOf(entry));
            else
                tracked.push([path, entry]);
        }
        const results = await awaitWithContext(Promise.all(tracked.map(([path, entry]) => entry.kind === "file" ? reads.read(path, context) : reads.list(path, context))), context);
        // A read that ended with the context answers nothing: the look is rejected as a whole.
        context.abortSignal?.throwIfAborted();
        const files = [];
        const directories = [];
        const unlisted = [];
        // Each directory with what this look saw of it (`undefined`: no answer, what was seen stays, but its omissions).
        const seen = [];
        let error;
        for (const [index, [path, entry]] of tracked.entries()) {
            // Defined: a read answers nothing only once the context ended, which rejected above.
            const result = results[index];
            if (entry.kind === "file") {
                files.push({ path, hashes: hashesOf(entry), read: result });
                continue;
            }
            const listing = result;
            if (listing.kind === "unknown") {
                unlisted.push(path);
                error = listing.error;
                // A child the sweep knows is gone leaves what was seen of its parent too, without a fresh listing of it.
                seen.push([entry, path, undefined]);
                continue;
            }
            const change = changeOf(path, entry.seen, listing);
            if (change !== undefined)
                directories.push(change);
            seen.push([entry, path, listing.kind === "gone" ? MISSING : listing]);
        }
        const commit = (omitted) => this.#commit(seen, omitted);
        return { files, elsewhere: others, directories, unlisted, error, commit };
    }
    /**
     * Makes what a look saw of the directories what was last seen (a directory it could not list keeps what was seen),
     * but the entries `omitted` names.
     */
    #commit(seen, omitted) {
        for (const [entry, path, saw] of seen) {
            const state = saw ?? entry.seen;
            entry.seen = state.kind === "listed" ? listedWithout(path, state, omitted) : state;
        }
    }
}
/**
 * `listing` of the directory at `dir` without the subdirectories `omitted` names in it (one it lists as a file or a link
 * stays: that entry is there); the listing itself when there are none.
 */
export function listedWithout(dir, listing, omitted) {
    const named = omitted.get(dir);
    if (named === undefined)
        return listing;
    const names = [...named].filter((name) => listing.directories.has(name));
    if (names.length === 0)
        return listing;
    const entries = new Map(listing.entries);
    const directories = new Set(listing.directories);
    for (const name of names) {
        entries.delete(name);
        directories.delete(name);
    }
    return { ...listing, entries, directories };
}
/** How the directory at `path`, last seen as `before`, changed by `now`; `undefined` when it did not. */
function changeOf(path, before, now) {
    if (now.kind === "gone")
        return before.kind === "missing" ? undefined : { kind: "went", path };
    if (before.kind !== "listed")
        return { kind: "new", path, listing: now, replaced: false };
    if (before.identity !== now.identity)
        return { kind: "new", path, listing: now, replaced: true };
    const names = changedEntries(before, now);
    return names.length === 0 ? undefined : { kind: "entries", path, names, listing: now };
}
/** Every reader's hash of a file entry. */
function hashesOf(entry) {
    return entry.readers === undefined ? [entry.hash] : [...entry.readers.values()];
}
/** The names that came, went, are another kind (a file, a directory) or name another link in `now` than in `before`. */
function changedEntries(before, now) {
    const changed = [];
    for (const [name, link] of now.entries) {
        if (before.entries.get(name) !== link || before.directories.has(name) !== now.directories.has(name))
            changed.push(name);
    }
    for (const name of before.entries.keys())
        if (!now.entries.has(name))
            changed.push(name);
    return changed;
}
//# sourceMappingURL=fingerprints.js.map