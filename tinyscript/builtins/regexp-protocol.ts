// The String and RegExp protocol (ECMA-262 22.1.3 and 22.2.6) where it meets guest code: a custom
// exec, a getter, a Proxy, a species constructor, a replaced protocol method, a replacement
// function. The C paths (builtin-regexp.c, builtin-string.c) answer a plain RegExp or string on the
// RegExp VM and DFA; these run as frames of their own, so each Get, Set and call is an ordinary one.
// They read no program-replaceable member: string text goes through regexp_substring and
// regexp_code_unit, and the functions they call are the originals (json_native).

// ToIntegerOrInfinity (7.1.5).
function rxInteger(value: unknown): number {
    const n = +(value as number);
    if (n !== n) return 0;
    if (n === Infinity || n === -Infinity) return n;
    return n - n % 1 + 0;
}

// ToLength (7.1.20).
function rxLength(value: unknown): number {
    const n = rxInteger(value);
    return n <= 0 ? 0 : n >= 9007199254740991 ? 9007199254740991 : n;
}

function rxObject(value: unknown): boolean {
    return value !== null && (typeof value === "object" || typeof value === "function");
}

function rxRequireObject(value: unknown): void {
    if (!rxObject(value)) type_error("RegExp method requires an object");
}

// SameValue (7.2.10).
function rxSame(left: unknown, right: unknown): boolean {
    if (left === right) return left !== 0 || 1 / (left as number) === 1 / (right as number);
    return left !== left && right !== right;
}

// Whether a string holds the code unit.
function rxHas(text: string, unit: number): boolean {
    for (let i = 0; i < text.length; i++) if (regexp_code_unit(text, i) === unit) return true;
    return false;
}

// The first index of a code unit in text from start, or -1.
function rxIndexOf(text: string, unit: number, start: number): number {
    for (let i = start; i < text.length; i++) if (regexp_code_unit(text, i) === unit) return i;
    return -1;
}

function rxSlice(text: string, start: number, end: number): string {
    return regexp_substring(text, start, end) as string;
}

// AdvanceStringIndex (22.2.7.3).
function rxAdvance(text: string, index: number, unicode: boolean): number {
    if (!unicode || index + 1 >= text.length) return index + 1;
    const lead = regexp_code_unit(text, index) as number;
    if (lead < 0xd800 || lead > 0xdbff) return index + 1;
    const trail = regexp_code_unit(text, index + 1) as number;
    return trail >= 0xdc00 && trail <= 0xdfff ? index + 2 : index + 1;
}

// Set(R, "lastIndex", value, true): a refusal is a TypeError in strict code.
function rxSetLastIndex(rx: unknown, value: unknown): void {
    (rx as any).lastIndex = value;
}

// RegExpExec (22.2.7.1).
function rxExec(rx: unknown, text: string): unknown {
    const exec = (rx as any).exec;
    if (typeof exec === "function") {
        const result = invokeCallback(rx, exec, text);
        if (result !== null && !rxObject(result)) type_error("The result of a RegExp exec must be an object or null");
        return result;
    }
    return invokeCallback(rx, regexpExec, text); // RegExpBuiltinExec, a TypeError for no RegExp.
}

// RegExp.prototype.test (22.2.6.16) whose RegExpExec calls an exec of the program's, or runs on an
// object that is no RegExp (builtin-regexp.c answers a RegExp with the built-in exec).
export function p6rRxTest(rx: unknown, string: unknown): unknown {
    rxRequireObject(rx);
    return rxExec(rx, `${string}`) !== null;
}

// ToString(Get(rx, "flags")): the built-in getter as rxFlags runs it, each flag a Get that may be
// the program's getter; any other flags property as it is.
function p6rFlags(rx: unknown): string {
    return p6r_builtin_flags(rx) ? rxFlags(rx) as string : `${(rx as any).flags}`;
}

// GetMethod (7.3.11).
function rxMethod(value: unknown, key: unknown): unknown {
    const method = (value as any)[key as PropertyKey];
    if (method === undefined || method === null) return undefined;
    requireCallable(method);
    return method;
}

// SpeciesConstructor(O, %RegExp%) (7.3.22).
function rxSpecies(rx: unknown): unknown {
    const constructor = (rx as any).constructor;
    if (constructor === undefined) return json_native("RegExp");
    if (!rxObject(constructor)) type_error("The RegExp's constructor is not an object");
    const species = (constructor as any)[Symbol.species];
    if (species === undefined || species === null) return json_native("RegExp");
    if (!arr_is_constructor(species)) type_error("The RegExp's species is not a constructor");
    return species;
}

// IsRegExp (7.2.8).
function rxIsRegExp(value: unknown): boolean {
    if (!rxObject(value)) return false;
    const matcher = (value as any)[Symbol.match];
    if (matcher !== undefined) return !!matcher;
    return regexp_original(value, 0) !== undefined;
}

// GetSubstitution (22.1.3.19.1).
function rxSubstitution(matched: string, text: string, position: number, captures: unknown[], named: unknown, template: string): string {
    let result = "";
    const size = text.length;
    let at = 0;
    while (at < template.length) {
        const unit = regexp_code_unit(template, at) as number;
        const next = regexp_code_unit(template, at + 1) as number;
        if (unit !== 36 /* $ */ || at + 1 >= template.length) {
            result += rxSlice(template, at, at + 1);
            at++;
        } else if (next === 36) {
            result += "$";
            at += 2;
        } else if (next === 96 /* ` */) {
            result += rxSlice(text, 0, position);
            at += 2;
        } else if (next === 38 /* & */) {
            result += matched;
            at += 2;
        } else if (next === 39 /* ' */) {
            const tail = position + matched.length;
            if (tail < size) result += rxSlice(text, tail, size);
            at += 2;
        } else if (next >= 48 && next <= 57) {
            const second = regexp_code_unit(template, at + 2) as number;
            let digits = second >= 48 && second <= 57 ? 2 : 1;
            let index = digits === 2 ? (next - 48) * 10 + (second - 48) : next - 48;
            if (index > captures.length && digits === 2) {
                digits = 1;
                index = next - 48;
            }
            if (index >= 1 && index <= captures.length) {
                const capture = captures[index - 1];
                if (capture !== undefined) result += capture as string;
            } else result += rxSlice(template, at, at + 1 + digits);
            at += 1 + digits;
        } else if (next === 60 /* < */) {
            const close = rxIndexOf(template, 62 /* > */, at);
            if (close < 0 || named === undefined) {
                result += "$<";
                at += 2;
            } else {
                const capture = (named as any)[rxSlice(template, at + 2, close)];
                if (capture !== undefined) result += `${capture}`;
                at = close + 1;
            }
        } else {
            result += "$";
            at++;
        }
    }
    return result;
}

// RegExp.prototype[@@search] (22.2.6.12).
export function rxSearch(rx: unknown, string: unknown): unknown {
    rxRequireObject(rx);
    const text = `${string}`;
    const previous = (rx as any).lastIndex;
    if (!rxSame(previous, 0)) rxSetLastIndex(rx, 0);
    const result = rxExec(rx, text);
    const current = (rx as any).lastIndex;
    if (!rxSame(current, previous)) rxSetLastIndex(rx, previous);
    if (result === null) return -1;
    return (result as any).index;
}

// RegExp.prototype[@@match] (22.2.6.8).
export function rxMatch(rx: unknown, string: unknown): unknown {
    rxRequireObject(rx);
    const text = `${string}`;
    const flags = p6rFlags(rx);
    if (!rxHas(flags, 103 /* g */)) return rxExec(rx, text);
    const unicode = rxHas(flags, 117 /* u */) || rxHas(flags, 118 /* v */);
    rxSetLastIndex(rx, 0);
    const found: unknown[] = [];
    let count = 0;
    while (true) {
        const result = rxExec(rx, text);
        if (result === null) return count === 0 ? null : found;
        const matched = `${(result as any)[0]}`;
        defineResult(found, count, matched);
        if (matched === "") rxSetLastIndex(rx, rxAdvance(text, rxLength((rx as any).lastIndex), unicode));
        count++;
    }
}

// RegExp.prototype[@@replace] (22.2.6.11).
export function rxReplace(rx: unknown, string: unknown, replaceValue: unknown): unknown {
    rxRequireObject(rx);
    const text = `${string}`;
    const size = text.length;
    const functional = typeof replaceValue === "function";
    const template = functional ? "" : `${replaceValue}`;
    const flags = p6rFlags(rx);
    const global = rxHas(flags, 103 /* g */);
    let unicode = false;
    if (global) {
        unicode = rxHas(flags, 117 /* u */) || rxHas(flags, 118 /* v */);
        rxSetLastIndex(rx, 0);
    }
    const results: unknown[] = [];
    let count = 0;
    while (true) {
        const result = rxExec(rx, text);
        if (result === null) break;
        defineResult(results, count, result);
        count++;
        if (!global) break;
        const matched = `${(result as any)[0]}`;
        if (matched === "") rxSetLastIndex(rx, rxAdvance(text, rxLength((rx as any).lastIndex), unicode));
    }
    const apply = json_native("Reflect.apply");
    let accumulated = "";
    let nextSource = 0;
    for (let k = 0; k < count; k++) {
        const result: any = results[k];
        const length = rxLength(result.length);
        const captureCount = length > 1 ? length - 1 : 0;
        const matched = `${result[0]}`;
        const index = rxInteger(result.index);
        const position = index < 0 ? 0 : index > size ? size : index;
        const captures: unknown[] = [];
        for (let n = 1; n <= captureCount; n++) {
            const capture = result[`${n}`];
            defineResult(captures, n - 1, capture === undefined ? undefined : `${capture}`);
        }
        let named = result.groups;
        let replacement: string;
        if (functional) {
            const args: unknown[] = [];
            defineResult(args, 0, matched);
            for (let n = 0; n < captureCount; n++) defineResult(args, n + 1, captures[n]);
            defineResult(args, captureCount + 1, position);
            defineResult(args, captureCount + 2, text);
            if (named !== undefined) defineResult(args, captureCount + 3, named);
            replacement = `${invokeCallback(undefined, apply, replaceValue, undefined, args)}`;
        } else {
            if (named !== undefined && named === null) type_error("Cannot convert null to an object");
            replacement = rxSubstitution(matched, text, position, captures, named, template);
        }
        if (position >= nextSource) {
            accumulated += rxSlice(text, nextSource, position) + replacement;
            nextSource = position + matched.length;
        }
    }
    if (nextSource >= size) return accumulated;
    return accumulated + rxSlice(text, nextSource, size);
}

// RegExp.prototype[@@split] (22.2.6.14).
export function rxSplit(rx: unknown, string: unknown, limit: unknown): unknown {
    rxRequireObject(rx);
    const text = `${string}`;
    const constructor: any = rxSpecies(rx);
    const flags = p6rFlags(rx);
    const unicode = rxHas(flags, 117 /* u */) || rxHas(flags, 118 /* v */);
    const sticky = rxHas(flags, 121 /* y */) ? flags : flags + "y";
    const splitter = new constructor(rx, sticky);
    const found: unknown[] = [];
    let count = 0;
    const most = limit === undefined ? 4294967295 : (limit as number) >>> 0;
    if (most === 0) return found;
    const size = text.length;
    if (size === 0) {
        if (rxExec(splitter, text) !== null) return found;
        defineResult(found, 0, text);
        return found;
    }
    let p = 0;
    let q = p;
    while (q < size) {
        rxSetLastIndex(splitter, q);
        const z: any = rxExec(splitter, text);
        if (z === null) {
            q = rxAdvance(text, q, unicode);
            continue;
        }
        const last = rxLength((splitter as any).lastIndex);
        const e = last < size ? last : size;
        if (e === p) {
            q = rxAdvance(text, q, unicode);
            continue;
        }
        defineResult(found, count, rxSlice(text, p, q));
        count++;
        if (count === most) return found;
        p = e;
        const length = rxLength(z.length);
        const captures = length > 1 ? length - 1 : 0;
        for (let i = 1; i <= captures; i++) {
            defineResult(found, count, z[`${i}`]);
            count++;
            if (count === most) return found;
        }
        q = p;
    }
    defineResult(found, count, rxSlice(text, p, size));
    return found;
}

// RegExp.prototype[@@matchAll] (22.2.6.9).
export function rxMatchAll(rx: unknown, string: unknown): unknown {
    rxRequireObject(rx);
    const text = `${string}`;
    const constructor: any = rxSpecies(rx);
    const flags = p6rFlags(rx);
    const matcher = new constructor(rx, flags);
    rxSetLastIndex(matcher, rxLength((rx as any).lastIndex));
    const bits = (rxHas(flags, 103 /* g */) ? 1 : 0) + (rxHas(flags, 117 /* u */) || rxHas(flags, 118 /* v */) ? 2 : 0);
    return regexp_string_iterator(matcher, text, bits);
}

// %RegExpStringIteratorPrototype%.next (22.2.9.2.1) short of its result object: the match, or null
// with the iterator marked done.
function rxIteratorMatch(iterator: unknown): unknown {
    const state: any = regexp_iterator(iterator, 0, undefined);
    if (state === undefined) return null;
    const rx = state[0], text: string = state[1], bits: number = state[2];
    if (bits >= 4) {
        regexp_iterator(iterator, 1, undefined);
        return null;
    }
    const match: any = rxExec(rx, text);
    if (match === null) {
        regexp_iterator(iterator, 1, undefined);
        return null;
    }
    if (bits % 2 === 0) {
        regexp_iterator(iterator, 2, undefined);
        return match;
    }
    if (`${match[0]}` === "") rxSetLastIndex(rx, rxAdvance(text, rxLength(rx.lastIndex), bits >= 2));
    return match;
}

// %RegExpStringIteratorPrototype%.next (22.2.9.2.1), its receiver checked in C.
export function rxIteratorNext(iterator: unknown): unknown {
    const match = rxIteratorMatch(iterator);
    if (match === null) return { value: undefined, done: true };
    return { value: match, done: false };
}

// A for-of's or a spread's step over a RegExp String Iterator whose matcher's exec is the
// program's: the match, or the done marker (arr_iter_answer of the iterator marked done).
export function rxIteratorStep(iterator: unknown): unknown {
    const match = rxIteratorMatch(iterator);
    if (match === null) return arr_iter_answer(iterator, 2); // TA_ARRAY_STEP_VALUE (src/builtin.h)
    return match;
}

// get RegExp.prototype.flags (22.2.6.4).
export function rxFlags(rx: unknown): unknown {
    rxRequireObject(rx);
    const r: any = rx;
    let text = "";
    if (r.hasIndices) text += "d";
    if (r.global) text += "g";
    if (r.ignoreCase) text += "i";
    if (r.multiline) text += "m";
    if (r.dotAll) text += "s";
    if (r.unicode) text += "u";
    if (r.unicodeSets) text += "v";
    if (r.sticky) text += "y";
    return text;
}

// RegExp.prototype.toString (22.2.6.17) where source or flags is read through guest code.
export function rxToString(rx: unknown): unknown {
    rxRequireObject(rx);
    const r: any = rx;
    return `/${r.source}/${r.flags}`;
}

// RegExp(pattern, flags) (22.2.4.1) where reading the pattern can run guest code, called or
// constructed with RegExp itself as the new target.
export function rxConstruct(pattern: unknown, flags: unknown, constructing: unknown): unknown {
    const regexp = json_native("RegExp");
    const like = rxIsRegExp(pattern);
    if (!constructing && like && flags === undefined && rxSame((pattern as any).constructor, regexp)) return pattern;
    let p: unknown = pattern, f: unknown = flags;
    const source = regexp_original(pattern, 0);
    if (source !== undefined) {
        p = source;
        if (flags === undefined) f = regexp_original(pattern, 1);
    } else if (like) {
        p = (pattern as any).source;
        if (flags === undefined) f = (pattern as any).flags;
    }
    const text = p === undefined ? "" : `${p}`;
    const letters = f === undefined ? "" : `${f}`;
    return invokeCallback(undefined, regexp, text, letters);
}

// String.prototype's match (which 0), matchAll (1) and search (2) (22.1.3.13, 22.1.3.14, 22.1.3.22).
export function rxStringProtocol(self: unknown, regexp: unknown, which: unknown): unknown {
    if (self === undefined || self === null) type_error("String.prototype method called on null or undefined");
    const key = which === 0 ? Symbol.match : which === 1 ? Symbol.matchAll : Symbol.search;
    if (regexp !== undefined && regexp !== null) {
        if (which === 1 && rxIsRegExp(regexp)) {
            const flags = (regexp as any).flags;
            if (flags === undefined || flags === null) type_error("String.prototype.matchAll requires the RegExp's flags");
            if (!rxHas(`${flags}`, 103 /* g */)) type_error("String.prototype.matchAll requires a global RegExp");
        }
        const method = rxMethod(regexp, key);
        if (method !== undefined) return invokeCallback(regexp, method, self);
    }
    const text = `${self}`;
    const rx = invokeCallback(undefined, json_native("RegExp"), regexp, which === 1 ? "g" : undefined); // RegExpCreate
    const method = (rx as any)[key];
    requireCallable(method);
    return invokeCallback(rx, method, text);
}

// String.prototype.replace and replaceAll and RegExp.prototype[@@replace] with a replacement
// function, the matches found in C: each call's arguments (the matched text, the captures, the
// position at positionAt, S and the groups), then the text with each match replaced.
export function rxReplaceFound(replace: unknown, text: unknown, calls: unknown, positionAt: unknown): unknown {
    const found: any = calls;
    const apply = json_native("Reflect.apply");
    const parts: unknown[] = [];
    for (let i = 0; i < found.length; i++) {
        const args: any = found[i];
        const replacement = `${invokeCallback(undefined, apply, replace, undefined, args)}`;
        defineResult(parts, 3 * i, args[positionAt as number]);
        defineResult(parts, 3 * i + 1, (args[0] as string).length);
        defineResult(parts, 3 * i + 2, replacement);
    }
    return regexp_compose(text, parts);
}
