// Watchable document addresses (slice 6a §11; decision "One retirement mechanism"): the frames of a source that
// follows one address, a singleton's slot or one key of a keyed slot. A change arrives with its ops, a write over
// another base as a root replacement, a retirement as `[["r", initial()]]` with the `retired` flag, and a document
// created after a retirement in the same batch as one root replacement with the flag.
import { Source } from "../state/internal.js";
const NO_OPS = [];
/** A source following one document address; `value` is the document's, or `initial()` while it is absent. */
export class AddressSource extends Source {
    /** The ops of the current batch's frame, and whether the document was retired in it. */
    #ops = NO_OPS;
    #retired = false;
    deliver(context) {
        this.publish(this.value, this.#ops, this.#retired, context);
        this.#ops = NO_OPS;
        this.#retired = false;
    }
    /**
     * A commit wrote the document, which read `before`: its ops, or a root replacement when the draft started from
     * another base or the document was retired earlier in the batch.
     */
    written(before, prepared) {
        // The ops are kept for a frame, which only a watched source gets: an unwatched one keeps none.
        if (this.watched)
            this.#ops = prepared.base === before && !this.#retired ? prepared.ops : [["r", prepared.value]];
        this.changed();
    }
    /** The document was retired: it reads `initial` again, and the frame says so. */
    retired(initial) {
        // Reset by the frame, which only a watched source gets.
        if (this.watched) {
            this.#ops = [["r", initial]];
            this.#retired = true;
        }
        this.changed();
        this.retiredInBatch();
    }
    /** The value changed outside a commit (a migration, a load): a root replacement. */
    replaced() {
        if (this.watched)
            this.#ops = [["r", this.value]];
        this.changed();
    }
}
//# sourceMappingURL=address-source.js.map