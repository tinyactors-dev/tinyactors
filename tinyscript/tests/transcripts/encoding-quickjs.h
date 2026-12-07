/* TextEncoder and TextDecoder (UTF-8 only) for the QuickJS-ng drivers, which QuickJS-ng lacks and
 * Tinyscript has built in: the Encoding standard's UTF-8 encoder (a lone surrogate as U+FFFD) and
 * decoder (each maximal invalid subpart as U+FFFD, or a TypeError when fatal; a leading BOM dropped
 * unless ignoreBOM). Two C functions do the bytes; a script of classes over them makes the
 * interfaces, as a program sees them. The drivers include it after quickjs.h. */
#ifndef TINYSCRIPT_ENCODING_QUICKJS_H
#define TINYSCRIPT_ENCODING_QUICKJS_H

#include <stdlib.h>
#include <string.h>

/* encode(string): its UTF-8 in a new Uint8Array. QuickJS-ng writes a lone surrogate as its three
 * bytes (ED A0..BF xx), which the standard's encoder replaces with U+FFFD. */
static JSValue encoding_encode(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    size_t length;
    const char *text = count ? JS_ToCStringLen(context, &length, arguments[0]) : NULL;
    if (text == NULL) return JS_EXCEPTION;
    uint8_t *bytes = malloc(length + 1);
    memcpy(bytes, text, length);
    JS_FreeCString(context, text);
    for (size_t index = 0; index + 2 < length; ++index)
        if (bytes[index] == 0xed && bytes[index + 1] >= 0xa0) {
            bytes[index] = 0xef;
            bytes[index + 1] = 0xbf;
            bytes[index + 2] = 0xbd;
            index += 2;
        }
    JSValue result = JS_NewUint8ArrayCopy(context, bytes, length);
    free(bytes);
    return result;
}

/* The length of the valid UTF-8 sequence at bytes, or of its maximal invalid subpart (at least 1)
 * with *valid false. */
static size_t encoding_sequence(const uint8_t *bytes, size_t left, bool *valid)
{
    uint8_t lead = bytes[0];
    size_t need = lead < 0x80 ? 0 : lead >= 0xc2 && lead <= 0xdf ? 1 : lead >= 0xe0 && lead <= 0xef ? 2 :
        lead >= 0xf0 && lead <= 0xf4 ? 3 : SIZE_MAX;
    *valid = need != SIZE_MAX;
    if (!*valid) return 1;
    uint8_t low = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
    uint8_t high = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
    for (size_t index = 1; index <= need; ++index) {
        if (index >= left || bytes[index] < low || bytes[index] > high) {
            *valid = false;
            return index;
        }
        low = 0x80;
        high = 0xbf;
    }
    return need + 1;
}

/* decode(bytes, fatal, ignoreBOM): the string the bytes of a Uint8Array decode to. */
static JSValue encoding_decode(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    size_t length;
    const uint8_t *bytes = count ? JS_GetUint8Array(context, &length, arguments[0]) : NULL;
    if (bytes == NULL) return JS_EXCEPTION;
    bool fatal = count > 1 && JS_ToBool(context, arguments[1]);
    bool keep_bom = count > 2 && JS_ToBool(context, arguments[2]);
    size_t start = !keep_bom && length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf ? 3 : 0;
    uint8_t *out = malloc(length * 3 + 1);
    size_t written = 0;
    for (size_t index = start; index < length;) {
        bool valid;
        size_t step = encoding_sequence(bytes + index, length - index, &valid);
        if (valid) memcpy(out + written, bytes + index, step), written += step;
        else if (fatal) {
            free(out);
            return JS_ThrowTypeError(context, "The encoded data was not valid for encoding utf-8");
        } else out[written++] = 0xef, out[written++] = 0xbf, out[written++] = 0xbd;
        index += step;
    }
    JSValue result = JS_NewStringLen(context, (const char *)out, written);
    free(out);
    return result;
}

static const char encoding_classes[] =
    "(() => {\n"
    "  const encode = globalThis.__encodingEncode, decode = globalThis.__encodingDecode;\n"
    "  delete globalThis.__encodingEncode; delete globalThis.__encodingDecode;\n"
    "  const label = (value) => { const name = String(value).trim().toLowerCase();\n"
    "    if (name !== 'utf-8' && name !== 'utf8' && name !== 'unicode-1-1-utf-8') throw new RangeError(`The \"${value}\" encoding is not supported`); };\n"
    "  class TextEncoder { get encoding() { return 'utf-8'; } encode(input = '') { return encode(String(input)); } }\n"
    "  class TextDecoder {\n"
    "    #fatal; #ignoreBOM;\n"
    "    constructor(name = 'utf-8', options = {}) { label(name); this.#fatal = !!options.fatal; this.#ignoreBOM = !!options.ignoreBOM; }\n"
    "    get encoding() { return 'utf-8'; } get fatal() { return this.#fatal; } get ignoreBOM() { return this.#ignoreBOM; }\n"
    "    decode(input) {\n"
    "      const bytes = input === undefined ? new Uint8Array(0) : ArrayBuffer.isView(input) ?\n"
    "        new Uint8Array(input.buffer, input.byteOffset, input.byteLength) : new Uint8Array(input);\n"
    "      return decode(bytes, this.#fatal, this.#ignoreBOM);\n"
    "    }\n"
    "  }\n"
    "  globalThis.TextEncoder = TextEncoder; globalThis.TextDecoder = TextDecoder;\n"
    "})();\n";

static void encoding_install(JSContext *context)
{
    JSValue global = JS_GetGlobalObject(context);
    JS_SetPropertyStr(context, global, "__encodingEncode", JS_NewCFunction(context, encoding_encode, "encode", 1));
    JS_SetPropertyStr(context, global, "__encodingDecode", JS_NewCFunction(context, encoding_decode, "decode", 3));
    JS_FreeValue(context, global);
    JS_FreeValue(context, JS_Eval(context, encoding_classes, sizeof encoding_classes - 1, "<encoding>", JS_EVAL_TYPE_GLOBAL));
}

#endif
