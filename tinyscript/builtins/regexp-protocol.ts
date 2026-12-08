// The String and RegExp protocol (ECMA-262 22.1.3 and 22.2.6) where it meets guest code: a
// replacement function's calls. The C paths (builtin-regexp.c, builtin-string.c) find the matches
// of a plain RegExp or string; these run as frames of their own, so each call is an ordinary call.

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
