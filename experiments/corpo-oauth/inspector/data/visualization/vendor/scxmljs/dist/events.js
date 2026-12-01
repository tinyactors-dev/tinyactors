/** Shared constants and the SCXML event shape. */
export const SCXML_NS = "http://www.w3.org/2005/07/scxml";
/** The SCXML Event I/O Processor type URI (spec §C.1). */
export const SCXML_IOPROCESSOR = "http://www.w3.org/TR/scxml/#SCXMLEventProcessor";
/** Types accepted by `<invoke>` for SCXML child sessions. */
export const SCXML_INVOKE_TYPES = new Set(["scxml", "http://www.w3.org/TR/scxml/", "http://www.w3.org/TR/scxml"]);
/**
 * Event descriptor matching (spec §3.12.1): a descriptor matches an event
 * name if its tokens are a prefix of the name's tokens. "*" matches every
 * event; a trailing ".*" is ignored.
 */
export function nameMatch(descriptors, name) {
    const tokens = name.split(".");
    return descriptors.some((d) => {
        if (d === "*")
            return true;
        const want = d.replace(/\.\*$/, "").replace(/\.$/, "").split(".");
        if (want.length > tokens.length)
            return false;
        return want.every((t, i) => t === tokens[i]);
    });
}
/** CSS2 time values: "1.5s", "250ms". Returns milliseconds, or NaN when invalid. */
export function parseDelay(v) {
    if (typeof v === "number")
        return v >= 0 ? v : NaN;
    const m = /^\s*(\d*\.?\d+)\s*(ms|s)\s*$/.exec(String(v ?? ""));
    if (!m)
        return NaN;
    const n = parseFloat(m[1]);
    return m[2] === "s" ? n * 1000 : n;
}
//# sourceMappingURL=events.js.map