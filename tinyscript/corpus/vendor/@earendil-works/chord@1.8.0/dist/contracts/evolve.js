// Evolution: `evolve(previous, (e) => e...)` appends the next version of a history with structured edits.
import { contractData, createContract, } from "./contract.js";
import { admissionData, checkKeys, checkMembers, checkTickNames, entriesOf, eventSnapshot, keyedSnapshot, memberPath, readMethod, readTick, } from "./declare.js";
import { materialize } from "./fingerprint.js";
import { sameTicks } from "./images.js";
import { Followed, Method } from "./schema.js";
import { snapshotArguments, snapshotSchema } from "./snapshot.js";
import { recordGiven, versionTicks } from "./ticks.js";
/**
 * Appends the next version (`previous.version + 1`) with the edits `edit` makes; `edit` must return the editor it was
 * given. Params, and whether a member is given by some tick, never change: a change to either is a new history base
 * (slice 15 §1.1, D153).
 */
export function evolve(previous, edit) {
    const draft = new Draft(contractData(previous));
    // The editor interfaces track the edits in the types; at runtime every edit returns the same editor.
    editWith(draft, edit, `${draft.path}: evolve`);
    return createContract(draft.next());
}
/**
 * Runs `edit` on `editor` (contracts' and tables' rule): an edit returning anything but the editor it was given throws
 * (`what` names the call).
 */
export function editWith(editor, edit, what) {
    if (edit(editor) !== editor)
        throw new Error(`${what} must return the editor it was given`);
}
/** The next version under construction, and the editor of both kinds. Every edit is checked as it is made. */
class Draft {
    kind;
    path;
    #data;
    #version;
    /**
     * Its members; `queries`, ordered and `cached` members are carried over as they are: no edit changes one yet (slice
     * 14's carry-over, ERNDL-1318).
     */
    #members;
    /** Its ticks as declared (a remote contract's). */
    #ticks;
    /** The previous version's ticks mapped to the draft's, edit by edit (the version's `tickStep`). */
    #images;
    #followed;
    #kinds;
    #changes = [];
    /** The admission of the next version: the previous one's unless `admission(schema)` replaced it. */
    #admission;
    constructor(data) {
        const current = data.versions.at(-1);
        const { state, methods, keyed, events, queries, ordered, cached } = current.members;
        this.kind = data.kind;
        this.#data = data;
        this.#version = current.version + 1;
        this.path = `${data.name} v${this.#version}`;
        this.#members = {
            state: new Map(state),
            methods: new Map(methods),
            keyed: new Map(keyed),
            events: new Map(events),
            queries,
            ordered,
            cached,
        };
        this.#ticks = new Map(current.ticks.map(({ name, label, gives }) => [name, { label, gives }]));
        this.#images = new Map(sameTicks(current.ticks));
        this.#followed = new Set(current.followed);
        this.#kinds = new Map(data.kinds);
        this.#admission = data.admission;
    }
    admission(schema) {
        if (this.kind === "local")
            throw new Error(`${this.path}.admission: only a remote contract has an admission`);
        this.#admission = admissionData(schema, `${this.path}.admission`);
        return this;
    }
    state(member, schema) {
        if (!this.#members.state.has(member))
            throw new Error(`${this.#path(member, "state")}: no such state member`);
        return this.#putState(member, schema);
    }
    addState(member, schema) {
        this.#refuseDeclared(member, this.#path(member, "state"));
        return this.#putState(member, schema);
    }
    removeState(member) {
        if (!this.#members.state.delete(member))
            throw new Error(`${this.#path(member, "state")}: no such state member`);
        this.#followed.delete(member);
        return this.#ungiven(member);
    }
    args(member, args) {
        return this.#changeMethod(member, args, undefined);
    }
    result(member, result) {
        return this.#changeMethod(member, undefined, result);
    }
    method(member, args, result) {
        return this.#changeMethod(member, args, result);
    }
    addMethod(member, args, result) {
        const path = this.#path(member, "method");
        this.#refuseDeclared(member, path);
        this.#members.methods.set(member, readMethod(new Method(args, result), path));
        this.#changes.push([member, "args"], [member, "result"]);
        return this.#checked();
    }
    removeMethod(member) {
        if (!this.#members.methods.delete(member))
            throw new Error(`${this.path}: no method "${member}"`);
        return this.#ungiven(member);
    }
    keyed(member, schema, key) {
        if (!this.#members.keyed.has(member))
            throw new Error(`${this.#path(member, "keyed")}: no such keyed member`);
        return this.#putKeyed(member, schema, key);
    }
    addKeyed(member, schema, key) {
        this.#refuseDeclared(member, this.#path(member, "keyed"));
        return this.#putKeyed(member, schema, key);
    }
    removeKeyed(member) {
        if (!this.#members.keyed.delete(member))
            throw new Error(`${this.#path(member, "keyed")}: no such keyed member`);
        return this;
    }
    event(member, schema) {
        if (!this.#members.events.has(member))
            throw new Error(`${this.#path(member, "event")}: no such event member`);
        return this.#putEvent(member, schema);
    }
    addEvent(member, schema) {
        this.#refuseDeclared(member, this.#path(member, "event"));
        return this.#putEvent(member, schema);
    }
    removeEvent(member) {
        if (!this.#members.events.delete(member))
            throw new Error(`${this.#path(member, "event")}: no such event member`);
        return this.#ungiven(member);
    }
    addTick(tick, declaration) {
        const path = this.#tickPath(tick);
        this.#newTick(tick, path);
        this.#ticks.set(tick, readTick(declaration, path));
        return this;
    }
    removeTick(tick) {
        this.#tick(tick);
        this.#ticks.delete(tick);
        return this.#replaceTick(tick, NO_NAMES);
    }
    renameTick(from, to) {
        const declared = this.#tick(from);
        this.#newTick(to, this.#tickPath(to));
        this.#ticks.delete(from);
        this.#ticks.set(to, declared);
        return this.#replaceTick(from, [to]);
    }
    changeTick(tick, change) {
        const declared = this.#tick(tick);
        const path = this.#tickPath(tick);
        checkKeys(change, ["label", "gives"], path);
        const { label, gives } = change;
        // Only an omitted field keeps its value; a supplied one is read as a declaration's (`null` is refused).
        const changed = {
            label: label === undefined ? declared.label : label,
            gives: gives === undefined ? declared.gives : gives,
        };
        this.#ticks.set(tick, readTick(changed, path));
        return this;
    }
    splitTick(from, targets) {
        this.#tick(from);
        const declared = entriesOf(targets, `${this.#tickPath(from)}: splitTick's targets`);
        if (declared.length < 2) {
            throw new Error(`${this.#tickPath(from)}: a split names at least two new ticks (one is renameTick)`);
        }
        // The targets first: one named like `from` is refused as declared (new names only).
        for (const [tick, declaration] of declared) {
            const path = this.#tickPath(tick);
            this.#newTick(tick, path);
            this.#ticks.set(tick, readTick(declaration, path));
        }
        this.#ticks.delete(from);
        return this.#replaceTick(from, declared.map(([tick]) => tick));
    }
    /**
     * The contract data with this version appended: its ticks checked against its members (names, cycles), whether
     * each member is given unchanged across the history (a remote contract's; a local one has no ticks), and the step
     * from the previous version's ticks (none when the edits changed no tick name: older images then carry over as they
     * are).
     */
    next() {
        const { kind, params, versions } = this.#data;
        const declared = versionTicks(this.#ticks, this.#members, `${this.path}.ticks`);
        const given = kind === "local"
            ? this.#data.given
            : recordGiven(this.#data.given, this.#members, declared.grantable, this.path);
        const ticks = this.#namesKept(declared) ? declared : { ...declared, step: this.#images };
        const version = materialize(kind, params, this.#version, this.#members, this.#followed, ticks, this.#changes);
        return { ...this.#data, versions: [...versions, version], kinds: this.#kinds, admission: this.#admission, given };
    }
    /** Whether the draft keeps the previous version's tick names: none added, removed, renamed or split. */
    #namesKept({ ticks }) {
        if (ticks.length !== this.#images.size)
            return false;
        for (const [tick, now] of this.#images)
            if (now.length !== 1 || now[0] !== tick)
                return false;
        return true;
    }
    /** The declared tick `tick`; one the draft lacks is refused. */
    #tick(tick) {
        if (this.kind === "local")
            throw new Error(`${this.path}: only a remote contract has ticks`);
        const declared = this.#ticks.get(tick);
        if (declared === undefined)
            throw new Error(`${this.#tickPath(tick)}: no such tick`);
        return declared;
    }
    /** Refuses `tick` as a new tick's name: a local contract's, one declared now, a member's (ever) or a reserved one. */
    #newTick(tick, path) {
        if (this.kind === "local")
            throw new Error(`${this.path}: only a remote contract has ticks`);
        this.#refuseDeclared(tick, path);
        checkTickNames([tick], this.#kinds, () => path);
    }
    /** `tick` is gone or became `now`: every `gives` naming it names `now`, and so do the previous ticks' images. */
    #replaceTick(tick, now) {
        for (const [name, declared] of this.#ticks) {
            if (!declared.gives.includes(tick))
                continue;
            // A set: a name `now` holds may be given already (a JavaScript caller named it before it was a tick).
            const gives = [...new Set([...declared.gives.filter((given) => given !== tick), ...now])].sort();
            this.#ticks.set(name, { label: declared.label, gives });
        }
        for (const [old, images] of this.#images) {
            if (images.includes(tick))
                this.#images.set(old, images.flatMap((image) => (image === tick ? now : [image])));
        }
        return this;
    }
    /** Removed member `member` leaves every tick's `gives`. */
    #ungiven(member) {
        for (const [name, declared] of this.#ticks) {
            if (declared.gives.includes(member)) {
                this.#ticks.set(name, { label: declared.label, gives: declared.gives.filter((given) => given !== member) });
            }
        }
        return this;
    }
    /** Sets state member `member`'s schema, followed when `declared` is `listOf`/`whileFollowed` (else plain). */
    #putState(member, declared) {
        const schema = declared instanceof Followed ? declared.schema : declared;
        if (declared instanceof Followed)
            this.#followed.add(member);
        else
            this.#followed.delete(member);
        this.#members.state.set(member, snapshotSchema(schema, this.#path(member, "state")));
        this.#changes.push([member, "state"]);
        return this.#checked();
    }
    #putEvent(member, schema) {
        this.#members.events.set(member, eventSnapshot(schema, this.#path(member, "event")));
        this.#changes.push([member, "event"]);
        return this.#checked();
    }
    #putKeyed(member, schema, key) {
        if (this.kind === "remote")
            throw new Error(`${this.#path(member, "keyed")}: keyed members are only in local contracts`);
        this.#members.keyed.set(member, keyedSnapshot(schema, key, this.#path(member, "keyed")));
        this.#changes.push([member, "keyed"]);
        return this.#checked();
    }
    /** Changes the given sides of a method. */
    #changeMethod(member, args, result) {
        const old = this.#members.methods.get(member);
        if (old === undefined)
            throw new Error(`${this.path}: no method "${member}"`);
        const path = this.#path(member, "method");
        const newArgs = args === undefined ? undefined : snapshotArguments(args, `${path}.args`);
        const newResult = result === undefined ? undefined : snapshotSchema(result, `${path}.result`);
        this.#members.methods.set(member, { args: newArgs ?? old.args, result: newResult ?? old.result });
        if (newArgs !== undefined)
            this.#changes.push([member, "args"]);
        if (newResult !== undefined)
            this.#changes.push([member, "result"]);
        return this.#checked();
    }
    /** Refuses `name` for a new member or tick when a member or tick of the draft has it. */
    #refuseDeclared(name, path) {
        const declared = Object.values(this.#members);
        if (declared.some((members) => members.has(name)) || this.#ticks.has(name)) {
            throw new Error(`${path}: already declared`);
        }
    }
    #path(member, kind) {
        return memberPath(this.path, this.kind, member, kind);
    }
    #tickPath(tick) {
        return `${this.path}.ticks.${tick}`;
    }
    /** A member's kind never changes, also not after a removal, and a name is a member or a tick (D149). */
    #checked() {
        checkMembers(this.#members, this.#kinds, (member, kind) => this.#path(member, kind));
        return this;
    }
}
const NO_NAMES = [];
//# sourceMappingURL=evolve.js.map