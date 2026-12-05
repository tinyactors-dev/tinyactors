// The policy every image processor shares, so their behaviour cannot drift: when an image goes back as it is, the
// size it is fitted to, and the encode loop (PNG, then JPEG at falling qualities, JPEG first for a JPEG source; then
// 3/4 smaller each round, down to 1x1, until the base64 fits). The processors bring the mechanics: decoding, turning
// upright, resizing, encoding.
import { detectSupportedImageMimeType } from "../tools/image.js";
import { base64Length, INLINE_IMAGE_TYPES, toBase64, } from "../tools/image-processor.js";
/** JPEG qualities tried in order. */
const JPEG_QUALITIES = [80, 70, 55, 40];
/**
 * Whether an image may go back as it is, its size aside: a type providers take inline that its bytes are (an image
 * declared as another type goes back re-encoded, never under the wrong type), already upright (EXIF `orientation` 1),
 * and its base64 within the byte limit.
 */
export function mayReturnAsIs(bytes, mimeType, orientation, limits) {
    return (INLINE_IMAGE_TYPES.has(mimeType) &&
        detectSupportedImageMimeType(bytes) === mimeType &&
        orientation === 1 &&
        base64Length(bytes.byteLength) <= limits.maxBytes);
}
/** Whether `size` is within the limits' width and height. */
export function withinLimits(size, limits) {
    return size.width <= limits.maxWidth && size.height <= limits.maxHeight;
}
/** The largest size within the limits' width and height with `size`'s aspect, never larger, at least 1x1. */
export function fittedSize(size, limits) {
    const scale = Math.min(1, limits.maxWidth / size.width, limits.maxHeight / size.height);
    return { width: Math.max(1, Math.round(size.width * scale)), height: Math.max(1, Math.round(size.height * scale)) };
}
/**
 * `encoder`'s image, upright at `from` before resizing, as the first encoding whose base64 fits `maxBytes`: at
 * `first`, the encoder's starting size, then 3/4 smaller each round, down to 1x1; `undefined` when not even that fits.
 * `resized` is set when the size changed, `convertedFrom` when the format differs from `mimeType`, the source's
 * declared type.
 */
export function encodeToFit(encoder, from, first, mimeType, maxBytes) {
    const jpegFirst = mimeType === "image/jpeg";
    for (let size = first;; size = smaller(size)) {
        if (size !== first)
            encoder.shrink(size);
        const encoded = encodeWithin(encoder, maxBytes, jpegFirst);
        if (encoded !== undefined) {
            const resized = size.width === from.width && size.height === from.height ? {} : { resized: { from, to: size } };
            const converted = encoded.mimeType === mimeType ? {} : { convertedFrom: mimeType };
            return { ...encoded, ...converted, ...resized };
        }
        if (size.width === 1 && size.height === 1)
            return undefined;
    }
}
/** `size` scaled to 3/4, at least 1x1. */
function smaller(size) {
    return { width: Math.max(1, Math.floor(size.width * 0.75)), height: Math.max(1, Math.floor(size.height * 0.75)) };
}
/**
 * The image at its current size in the first encoding whose base64 fits `maxBytes`: PNG, then JPEG at falling
 * qualities, or the JPEG qualities first when `jpegFirst`; `undefined` if none fits.
 */
function encodeWithin(encoder, maxBytes, jpegFirst) {
    const png = { mimeType: "image/png", encode: () => encoder.png() };
    const jpegs = JPEG_QUALITIES.map((quality) => ({ mimeType: "image/jpeg", encode: () => encoder.jpeg(quality) }));
    for (const candidate of jpegFirst ? [...jpegs, png] : [png, ...jpegs]) {
        const bytes = candidate.encode();
        if (bytes !== undefined && base64Length(bytes.byteLength) <= maxBytes) {
            return { data: toBase64(bytes), mimeType: candidate.mimeType };
        }
    }
    return undefined;
}
//# sourceMappingURL=encode.js.map