export class Announcer {
    region;
    opts;
    #last = 0;
    #timer;
    #pending = "";
    constructor(region, opts) {
        this.region = region;
        this.opts = opts;
    }
    say(text, urgent = false) {
        const now = Date.now(); // real time on purpose: see above
        const wait = this.#last + this.opts.interval() - now;
        clearTimeout(this.#timer);
        if (urgent || this.opts.paused() || wait <= 0) {
            this.#last = now;
            this.#pending = "";
            // repeat identical messages: alternate a trailing no-break space so the change registers
            this.region.textContent = this.region.textContent === text ? `${text} ` : text;
            return;
        }
        this.#pending = text;
        this.#timer = setTimeout(() => this.say(this.#pending, true), wait);
    }
    dispose() {
        clearTimeout(this.#timer);
    }
}
/** The live region element itself (visually hidden). */
export const SR_ONLY_CSS = ".sr-only { position: absolute; width: 1px; height: 1px; margin: -1px; padding: 0; overflow: hidden; clip-path: inset(50%); white-space: nowrap; border: 0; }";
//# sourceMappingURL=announcer.js.map