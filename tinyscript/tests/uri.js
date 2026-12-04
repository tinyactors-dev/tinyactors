function malformed(decode, input) {
    try { decode(input); return false; }
    catch (error) { return Error.isError(error) && error.name === "URIError"; }
}
export function main() {
    const path = "https://x/a b?currency=€&key=🪲#tab";
    const encoded = "https://x/a%20b?currency=%E2%82%AC&key=%F0%9F%AA%B2#tab";
    if (encodeURI(path) !== encoded || decodeURI(encoded) !== path) return 1;
    const delimiters = ";/?:@&=+$,#";
    const escaped = "%3B%2F%3F%3A%40%26%3D%2B%24%2C%23";
    if (encodeURI(delimiters) !== delimiters || encodeURIComponent(delimiters) !== escaped) return 2;
    if (decodeURI("%2f%3F%23+a%20b") !== "%2f%3F%23+a b" || decodeURIComponent(escaped) !== delimiters) return 3;
    if (encodeURIComponent("-_.!~*'()") !== "-_.!~*'()" || encodeURIComponent("[]%") !== "%5B%5D%25") return 4;
    if (decodeURIComponent("%00%7f%C2%80") !== "\u0000\u007f\u0080" ||
        decodeURI("\ud800%20") !== "\ud800 " || decodeURIComponent("%25") !== "%") return 5;
    const decode = decodeURIComponent;
    if (decode !== globalThis.decodeURIComponent || decode.name !== "decodeURIComponent" || decode.length !== 1) return 6;
    if (!malformed(decode, "%") || !malformed(decode, "%2") || !malformed(decodeURI, "%Ｆ0") ||
        !malformed(decode, "%C0%AF") || !malformed(decode, "%ED%A0%80") || !malformed(decode, "%F4%90%80%80") ||
        !malformed(decode, "%C2") || !malformed(decode, "%C2%41") || !malformed(decode, "%E0%A0!")) return 7;
    if (!malformed(encodeURI, "\ud800") || !malformed(encodeURIComponent, "ok\udc00")) return 8;
    if (Reflect.apply(decode, null, ["%e2%82%ac"]) !== "€" || encodeURI() !== "undefined" ||
        encodeURIComponent(42n) !== "42" || decodeURI(false) !== "false" || encodeURI(null) !== "null" ||
        encodeURIComponent(["a", "b"]) !== "a%2Cb") return 9;
    try { encodeURI(Symbol("url")); return 10; }
    catch (error) { if (error.name !== "TypeError") return 11; }
    globalThis.decodeURIComponent = encodeURIComponent;
    if (decodeURIComponent("?") !== "%3F" || decode("%3f") !== "?") return 12;
    globalThis.decodeURIComponent = decode;
    if (escape("@*_+-./ ~!") !== "@*_+-./%20%7E%21" || escape("é🪲") !== "%E9%uD83E%uDEB2") return 13;
    if (unescape("%c3%a9") !== "Ã©" || unescape("%ud800") !== "\ud800" || escape("\udc00") !== "%uDC00") return 14;
    if (unescape("%U0041%u123%4g%u00%41") !== "%U0041%u123%4g%u00A" || unescape("%2541") !== "%41") return 15;
    if (escape !== globalThis.escape || unescape(undefined) !== "undefined" || escape(25) !== "25") return 16;
    try { unescape([[Symbol("id")]]); return 17; }
    catch (error) { if (error.name !== "TypeError") return 18; }
    try { String([Symbol("id")]); return 19; }
    catch (error) { if (error.name !== "TypeError") return 20; }
    return 0;
}
