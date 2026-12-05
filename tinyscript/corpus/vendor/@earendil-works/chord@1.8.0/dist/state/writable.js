// Writables (slice 8 §2, design §17): `self.writable(initial)`, an in-process value its attempt sets, identity
// compared; a contribution, a derive source and an `on` source, never a state member.
import { FollowedSource } from "./native-source.js";
/** A writable: its value, set by its owner's code, delivered through the host's batch. */
export class WritableSource extends FollowedSource {
    #value;
    #ownership;
    constructor(initial, owner, batch) {
        super(batch);
        this.#value = initial;
        this.#ownership = { kind: "owned", owner };
    }
    get value() {
        return this.#value;
    }
    set(value) {
        const ownership = this.#ownership;
        if (ownership.kind === "ended")
            throw ownership.error;
        ownership.owner.assertUsable();
        // The cost guard: setting the value it has costs one comparison past the seal check.
        if (value === this.#value)
            return;
        const batch = this.batch;
        batch.assertNotComputing("writable.set");
        this.#change(value, batch, ownership.owner.context);
    }
    /**
     * Adopts `value` in the batch running now, or in one of its own. Apart from `set`: a closure there would make every
     * `set` allocate its context, the same value's too.
     */
    #change(value, batch, context) {
        batch.within(() => {
            this.#value = value;
            this.changed();
        }, context);
    }
    /**
     * Its attempt ended with `error`: its watches end `ended`, `set` throws `error`, its value stays readable; it keeps
     * neither its attempt nor the host.
     */
    detach(error) {
        // Kept by `set`: its stack is made text now, so it holds none of the frames' objects.
        void error.stack;
        this.#ownership = { kind: "ended", error };
        this.end();
    }
}
//# sourceMappingURL=writable.js.map