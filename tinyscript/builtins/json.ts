// JSON.stringify (ECMA-262 25.5.2) and JSON.parse with a reviver (25.5.1) where they meet guest code:
// a replacer function or array, a toJSON, a getter, a Proxy, a Number or String object as the space,
// a reviver. The native serializer and parser (builtin-json.c) answer every other call in C; these
// run as frames of their own, so each getter, trap, toJSON, replacer or reviver is an ordinary call.

// What SerializeJSONProperty carries (25.5.2.2's state record): the replacer function, the property
// list, the gap, the stack of open values, depth of them in use, and Object.keys and Array.isArray,
// the originals, which a program's replaced members never are.
type JSONState = { replacer: unknown; keys: unknown; gap: string; stack: unknown[]; depth: number; list: unknown; isArray: unknown };

// SameValue (7.2.10).
function jsonSame(left: unknown, right: unknown): boolean {
    if (left === right) return left !== 0 || 1 / (left as number) === 1 / (right as number);
    return left !== left && right !== right;
}

// LengthOfArrayLike's ToLength (7.1.20) of a length already read.
function jsonLength(value: unknown): number {
    const n = +(value as number);
    return n > 0 ? (n >= 9007199254740991 ? 9007199254740991 : n - n % 1) : 0;
}

function jsonContains(list: unknown[], count: number, value: unknown): boolean {
    for (let i = 0; i < count; i++) if (list[i] === value) return true;
    return false;
}

// SerializeJSONProperty (25.5.2.2): the text of holder[key], or undefined when it has none.
function jsonProperty(state: JSONState, holder: unknown, key: string, indent: string): unknown {
    let value: unknown = (holder as any)[key];
    // An Object, a function or a callable Proxy too, or a BigInt: GetV(value, "toJSON").
    if (value !== null && (typeof value === "object" || typeof value === "function" || typeof value === "bigint")) {
        const toJSON = (value as any).toJSON;
        if (typeof toJSON === "function") value = invokeCallback(value, toJSON, key);
    }
    if (state.replacer !== undefined) value = invokeCallback(holder, state.replacer, key, value);
    if (value !== null && typeof value === "object") {
        const raw = json_is_raw(value);
        if (raw !== undefined) return raw;
        const boxed = json_wrapper(value);
        if (typeof boxed === "number") value = +(value as number);
        else if (typeof boxed === "string") value = `${value}`;
        else if (typeof boxed === "boolean" || typeof boxed === "bigint") value = boxed;
    }
    if (value === null) return "null";
    if (value === true) return "true";
    if (value === false) return "false";
    if (typeof value === "string") return json_quote(value);
    if (typeof value === "number") return value === value && value !== Infinity && value !== -Infinity ? `${value}` : "null";
    if (typeof value === "bigint") type_error("Do not know how to serialize a BigInt");
    if (value !== null && typeof value === "object")
        return invokeCallback(undefined, state.isArray, value) ? jsonArray(state, value, indent) : jsonObject(state, value, indent);
    return undefined;
}

// The members' texts joined as an object's or an array's, open and close its brackets.
function jsonJoin(state: JSONState, parts: string[], brackets: string, stepback: string, indent: string): string {
    if (parts.length === 0) return brackets;
    let text = brackets[0];
    for (let i = 0; i < parts.length; i++) {
        if (i > 0) text += ",";
        if (state.gap !== "") text += "\n" + indent;
        text += parts[i];
    }
    if (state.gap !== "") text += "\n" + stepback;
    return text + brackets[1];
}

function jsonEnter(state: JSONState, value: unknown): void {
    if (jsonContains(state.stack, state.depth, value)) type_error("Converting circular structure to JSON");
    defineResult(state.stack, state.depth, value);
    state.depth++;
}

// SerializeJSONObject (25.5.2.5).
function jsonObject(state: JSONState, value: unknown, stepback: string): string {
    jsonEnter(state, value);
    const indent = stepback + state.gap;
    const keys: any = state.keys !== undefined ? state.keys : invokeCallback(undefined, state.list, value);
    const parts: string[] = [];
    for (let i = 0; i < keys.length; i++) {
        const key: string = keys[i];
        const text = jsonProperty(state, value, key, indent);
        if (text === undefined) continue;
        defineResult(parts, parts.length, json_quote(key) + (state.gap !== "" ? ": " : ":") + text);
    }
    state.depth--;
    return jsonJoin(state, parts, "{}", stepback, indent);
}

// SerializeJSONArray (25.5.2.6).
function jsonArray(state: JSONState, value: unknown, stepback: string): string {
    jsonEnter(state, value);
    const indent = stepback + state.gap;
    const length = jsonLength((value as any).length);
    const parts: string[] = [];
    for (let index = 0; index < length; index++) {
        const text = jsonProperty(state, value, `${index}`, indent);
        defineResult(parts, index, text === undefined ? "null" : text);
    }
    state.depth--;
    return jsonJoin(state, parts, "[]", stepback, indent);
}

export function jsonStringify(value: unknown, replacer: unknown, space: unknown): unknown {
    const state: JSONState = { replacer: undefined, keys: undefined, gap: "", stack: [], depth: 0,
        list: json_native("Object.keys"), isArray: json_native("Array.isArray") };
    if (typeof replacer === "function") state.replacer = replacer;
    else if (replacer !== null && typeof replacer === "object" && invokeCallback(undefined, state.isArray, replacer)) {
        const keys: unknown[] = [];
        const length = jsonLength((replacer as any).length);
        for (let k = 0; k < length; k++) {
            const v = (replacer as any)[`${k}`];
            let item: unknown = undefined;
            if (typeof v === "string") item = v;
            else if (typeof v === "number") item = `${v}`;
            else if (v !== null && typeof v === "object") {
                const boxed = json_wrapper(v);
                if (typeof boxed === "string" || typeof boxed === "number") item = `${v}`;
            }
            if (item !== undefined && !jsonContains(keys, keys.length, item)) defineResult(keys, keys.length, item);
        }
        state.keys = keys;
    }
    if (space !== null && typeof space === "object") {
        const boxed = json_wrapper(space);
        if (typeof boxed === "number") space = +(space as number);
        else if (typeof boxed === "string") space = `${space}`;
    }
    if (typeof space === "number") {
        const width = space >= 10 ? 10 : space >= 1 ? space - space % 1 : 0;
        for (let i = 0; i < width; i++) state.gap += " ";
    } else if (typeof space === "string") state.gap = regexp_substring(space, 0, 10) as string;
    return jsonProperty(state, { "": value }, "", "");
}

// What InternalizeJSONProperty carries: the reviver, and the originals of Reflect.deleteProperty,
// Reflect.defineProperty, Object.keys and Array.isArray.
type JSONReviving = { reviver: unknown; remove: unknown; define: unknown; list: unknown; isArray: unknown };

// InternalizeJSONProperty (25.5.1.1), with the parse's snapshot of holder[name]: [the value parsed,
// its source text for a primitive, else its children's snapshots by index or key].
function jsonInternalize(reviving: JSONReviving, holder: unknown, name: string, snap: any): unknown {
    const value: any = (holder as any)[name];
    const unchanged = snap !== undefined && jsonSame(snap[0], value);
    if (value !== null && typeof value === "object") {
        const children: any = unchanged ? snap[1] : undefined;
        const listed = !!invokeCallback(undefined, reviving.isArray, value);
        const keys: any = listed ? undefined : invokeCallback(undefined, reviving.list, value);
        const length = listed ? jsonLength(value.length) : keys.length;
        for (let i = 0; i < length; i++) {
            const key: string = listed ? `${i}` : keys[i];
            const child = children === undefined || !!invokeCallback(undefined, reviving.isArray, children) !== listed ? undefined :
                children[listed ? i : key];
            const element = jsonInternalize(reviving, value, key, child);
            if (element === undefined) invokeCallback(undefined, reviving.remove, value, key);
            else invokeCallback(undefined, reviving.define, value, key,
                { __proto__: null, value: element, writable: true, enumerable: true, configurable: true });
        }
    }
    const context: any = unchanged && typeof snap[1] === "string" && (value === null || typeof value !== "object") ?
        { source: snap[1] } : {};
    return invokeCallback(holder, reviving.reviver, name, value, context);
}

export function jsonParse(text: unknown, reviver: unknown): unknown {
    const parsed: any = json_parse_source(`${text}`);
    if (typeof reviver !== "function") return parsed[0];
    const reviving: JSONReviving = { reviver: reviver, remove: json_native("Reflect.deleteProperty"),
        define: json_native("Reflect.defineProperty"), list: json_native("Object.keys"), isArray: json_native("Array.isArray") };
    return jsonInternalize(reviving, { "": parsed[0] }, "", parsed[1]);
}

// A program's JSON.parse or JSON.stringify call once the member is an accessor (d-patched-builtins):
// Get(JSON, key), then its call with the arguments the program wrote.
export function jsonCallLive(json: unknown, key: unknown, first: unknown, second: unknown, third: unknown, written: unknown): unknown {
    const member = (json as any)[key as string];
    requireCallable(member);
    if (written === 1) return invokeCallback(json, member, first);
    if (written === 2) return invokeCallback(json, member, first, second);
    return invokeCallback(json, member, first, second, third);
}
