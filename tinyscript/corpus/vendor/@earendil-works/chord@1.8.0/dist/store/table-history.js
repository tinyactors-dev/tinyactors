// A table's history (slice 6a §9; decision "Second spec review: the majority"): the versions from a base
// `defineTable` through each `evolveTable`, the migration each version recorded, and what an activation does with the
// version the store recorded: create the table, use it, migrate it from there, or refuse it.
/**
 * The plan for `definition` (the code's newest version) against `recorded`. A recorded version newer than the newest,
 * older than the history's base, or the same version with another fingerprint (a history edited in place) throws:
 * the object fails `broken`, the data stays.
 */
export function planTable(definition, recorded, what) {
    if (recorded === undefined)
        return { kind: "create" };
    const { version, state, fingerprint } = recorded;
    if (version > definition.version) {
        throw new Error(`${what}: the store has version ${version}, newer than the code's ${definition.version}`);
    }
    const versions = historyOf(definition);
    const at = versions.find((each) => each.version === version);
    if (at === undefined) {
        throw new Error(`${what}: the store has version ${version}, older than the history's base ${versions[0].version}`);
    }
    if (at.fingerprint !== fingerprint) {
        throw new Error(`${what}: version ${version} is recorded with another definition (a history edited in place)`);
    }
    if (state === "ready" && version === definition.version)
        return { kind: "ready" };
    if (state === "migrating" && at.evolution?.migration.step === undefined) {
        throw new Error(`${what}: version ${version} is recorded migrating, but has no data step to resume`);
    }
    if (state === "migrating") {
        return { kind: "migrate", versions: versions.filter((each) => each.version >= version), first: "resume" };
    }
    return { kind: "migrate", versions: versions.filter((each) => each.version > version), first: "begin" };
}
/** Every version of `definition`'s history, the base first. */
/** The versions of `definition`'s history, oldest (its base) first. */
export function historyOf(definition) {
    const versions = [];
    for (let at = definition; at !== undefined; at = at.evolution?.previous) {
        versions.unshift(at);
    }
    return versions;
}
//# sourceMappingURL=table-history.js.map