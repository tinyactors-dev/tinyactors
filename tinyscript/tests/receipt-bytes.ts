// A receipt's text as UTF-8 bytes and back, as a payment terminal sends it: the byte count, a
// round trip with a currency sign and an emoji, a damaged message decoded with replacement
// characters, the BOM a terminal prepends, and the fatal decoder's refusal.
export function receipt(): number {
    const encoder = new TextEncoder();
    const text = "Total: 12,50 € ☕";
    const bytes = encoder.encode(text);
    console.log(`${encoder.encoding} ${bytes.length} bytes`);
    const decoder = new TextDecoder();
    console.log(decoder.decode(bytes) === text ? "round trip ok" : "round trip differs");
    const damaged = new Uint8Array([0x4f, 0x4b, 0xe2, 0x82, 0x20, 0xff, 0x21]);
    console.log(JSON.stringify(decoder.decode(damaged)));
    const marked = new Uint8Array([0xef, 0xbb, 0xbf, 0x4f, 0x4b]);
    console.log(decoder.decode(marked).length, new TextDecoder("utf-8", { ignoreBOM: true }).decode(marked).length);
    try {
        new TextDecoder("utf-8", { fatal: true }).decode(damaged);
        console.log("fatal accepted");
    } catch (error) {
        console.log(error instanceof TypeError ? "fatal refused" : "fatal threw something else");
    }
    return bytes.length;
}
