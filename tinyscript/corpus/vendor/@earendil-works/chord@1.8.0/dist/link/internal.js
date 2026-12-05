// Links for Chord's layers: a host's end of a link (handshake, codec, checks, heartbeat and in-order handling), the
// message type, parts with their limits and compression, and errors in messages.
export { binaryCodec } from "./binary.js";
export { Channel } from "./channel.js";
export { errorFromWire, wireError } from "./errors.js";
export { CHAIN, checkMessage, NO_FOLLOW_SET, NO_FRESH, NO_RETIRED, originOf, RETRY_HOPS, } from "./message.js";
export { DeflatedPart, inflateAsync, linkLimits, openPart, originPart, oversized, } from "./part.js";
export { describeMessage, textCodec } from "./text.js";
export { jsonPart, parsePart, parsePayload, payloadPart, readUtf8 } from "./values.js";
//# sourceMappingURL=internal.js.map