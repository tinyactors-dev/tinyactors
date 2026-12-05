// @earendil-works/pi-images: decode an image, fit it into a size turned upright by its EXIF orientation, and encode it
// as PNG or JPEG, in WebAssembly (`pi-images.wasm`, no imports). A job is one instance with its own memory, which only
// grows while it lives: keep a job for a burst of images, then drop it, and the memory goes when it is collected.
/** Compiles `pi-images.wasm` from its bytes. Cloudflare Workers import it as a compiled module instead. */
export function compileImages(bytes) {
    return WebAssembly.compile(bytes);
}
/**
 * A new job: a fresh instance of `module`. Asynchronous because browsers refuse to instantiate modules of more than
 * 4 KB synchronously on their main thread.
 */
export async function openImageJob(module) {
    const instance = await WebAssembly.instantiate(module, {});
    // The module's exports, as `src/lib.rs` declares them.
    return new Job(instance.exports);
}
class Job {
    #exports;
    #memoryBytes;
    constructor(exports) {
        this.#exports = exports;
        this.#memoryBytes = exports.memory.buffer.byteLength;
    }
    get memoryBytes() {
        return this.#exports?.memory.buffer.byteLength ?? this.#memoryBytes;
    }
    check(bytes) {
        return this.#run((x) => this.#withInput(x, bytes, (pointer) => x.check(pointer, bytes.length) === 0 ? { width: x.source_width(), height: x.source_height() } : undefined));
    }
    fit(bytes, maxWidth, maxHeight, orientation) {
        return this.#run((x) => this.#withInput(x, bytes, (pointer) => x.fit(pointer, bytes.length, maxWidth, maxHeight, orientation) === 0
            ? {
                from: { width: x.source_width(), height: x.source_height() },
                width: x.image_width(),
                height: x.image_height(),
            }
            : undefined));
    }
    shrink(size) {
        this.#run((x) => x.shrink(size.width, size.height));
    }
    png() {
        return this.#run((x) => output(x, x.encode_png()));
    }
    jpeg(quality) {
        return this.#run((x) => output(x, x.encode_jpeg(quality)));
    }
    close() {
        if (this.#exports !== undefined)
            this.#memoryBytes = this.#exports.memory.buffer.byteLength;
        this.#exports = undefined;
    }
    /** Runs `work` on the instance; a trap closes the job, since the instance's state is then undefined. */
    #run(work) {
        const exports = this.#exports;
        if (exports === undefined)
            throw new Error("The image job is closed");
        try {
            return work(exports);
        }
        catch (error) {
            this.close();
            throw error;
        }
    }
    /** `use` with `bytes` copied into the instance, freed after it returns. */
    #withInput(exports, bytes, use) {
        // The previous image and encoding go first: the input then reuses their memory instead of growing it.
        exports.release();
        const pointer = exports.alloc(bytes.length);
        // A view made after `alloc`, which may have grown the memory.
        new Uint8Array(exports.memory.buffer, pointer, bytes.length).set(bytes);
        const result = use(pointer);
        // Freed at once: shrinking and encoding never need the input, so they reuse its memory.
        exports.dealloc(pointer, bytes.length);
        return result;
    }
}
/** The encoding of `length` bytes just made, as a view into the instance's memory. */
function output(exports, length) {
    return length < 0 ? undefined : new Uint8Array(exports.memory.buffer, exports.output_ptr(), length);
}
