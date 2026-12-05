// Document handles (slice 6a §1.2): what `self.document` returns, one per attempt and definition, a thin view of its
// object's slot bound to the attempt's seal token and the definition's version.
/**
 * A singleton's handle. Reads go to the slot (allowed after the seal); `change` and `retire` take the line under the
 * attempt's token. Exposed as a member or read by a derive, it resolves to the slot itself.
 */
export class Singleton {
    slot;
    token;
    /** The version of the definition it was declared with: the slot refuses it once its values are newer (R15). */
    version;
    constructor(slot, token, version) {
        this.slot = slot;
        this.token = token;
        this.version = version;
    }
    get value() {
        this.slot.definition.assertVersion(this.version);
        return this.slot.value;
    }
    async watch(context) {
        this.slot.definition.assertVersion(this.version);
        // The slot's values are this handle's documents.
        return this.slot.openWatch(context);
    }
    change(fn, context) {
        return this.slot.owner.tx(async (tx) => fn(await tx.draft(this)), this.token, context);
    }
    retire(context) {
        return this.slot.owner.tx((tx) => tx.retire(this), this.token, context);
    }
}
/**
 * A keyed handle: reads go to the slot; `change`, `retire` and cold reads take the line under the attempt's token. A
 * host-keyed one takes addresses (the slot's `keyOf` checks them) and yields them from `keys`.
 */
export class Keyed {
    slot;
    token;
    /** As `Singleton.version`. */
    version;
    #declarer;
    constructor(slot, token, version, declarer) {
        this.slot = slot;
        this.token = token;
        this.version = version;
        this.#declarer = declarer;
    }
    get(key, context) {
        try {
            return this.slot.get(this.slot.keyOf(key), this, context);
        }
        catch (error) {
            return Promise.reject(error);
        }
    }
    keys(context) {
        return this.slot.handleKeys(this, context);
    }
    async watch(key, context) {
        return this.slot.watch(this.slot.keyOf(key), this, context);
    }
    at(key) {
        // The source's values are this slot's documents.
        return this.#declarer.at(this.slot, this.slot.keyOf(key));
    }
    change(key, fn, context) {
        return this.slot.owner.tx(async (tx) => fn(await tx.draft(this, key)), this.token, context);
    }
    retire(key, context) {
        return this.slot.owner.tx((tx) => tx.retire(this, key), this.token, context);
    }
}
//# sourceMappingURL=handles.js.map