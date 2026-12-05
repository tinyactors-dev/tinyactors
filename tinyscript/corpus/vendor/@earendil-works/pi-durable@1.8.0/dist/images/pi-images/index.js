import { DEFAULT_IDLE_MS, PiImages } from "./processor.js";
/**
 * An `ImageProcessor` on pi-images, for `createCodingTools({ images })` and `/images/fit`. `module` is
 * `@earendil-works/pi-images/pi-images.wasm` compiled, or a promise of it: `/images/pi-images/node` reads and compiles
 * it, `/images/pi-images/cloudflare` imports it as a Workers module; a browser passes
 * `WebAssembly.compileStreaming(fetch(url))`.
 *
 * It prepares as Photon's processor does (`encode.ts` holds the policy both follow): an image already upright, in a
 * format providers take inline that its bytes are, and within the limits is returned as it is once it decodes;
 * otherwise it is decoded into the maximum width and height turned upright by its EXIF orientation, and encoded as PNG
 * or JPEG at falling qualities (JPEG first for JPEG sources), then 3/4 smaller at a time, until the base64 fits. The
 * format is read from the bytes; one providers do not take inline (BMP) becomes PNG. Scaling averages the area each
 * pixel covers.
 *
 * The work runs on the calling thread: about 0.2 s for a 12-megapixel JPEG, 0.3 s for a 6-megapixel PNG. A trap (the
 * library's 512 MiB memory ceiling, a panic) answers `undefined`, any other error rejects, and either loses only that
 * instance.
 */
export function createPiImages(module, options = {}) {
    return new PiImages(module, { kind: "idle", ms: options.idleMs ?? DEFAULT_IDLE_MS }, options.onDropped);
}
//# sourceMappingURL=index.js.map