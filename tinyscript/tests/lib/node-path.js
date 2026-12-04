// node:path for transcript programs: the POSIX functions, pure (decision
// d-node-shims). Written with character loops, since Tinyscript lacks
// String.prototype.split and Array.prototype.join.

export const sep = "/";
export const delimiter = ":";

function segments(path) {
    const parts = [];
    let current = "";
    for (let index = 0; index < path.length; index++) {
        const character = path.charAt(index);
        if (character === "/") {
            parts.push(current);
            current = "";
        } else current += character;
    }
    parts.push(current);
    return parts;
}

export function normalize(path) {
    if (path.length === 0) return ".";
    const absolute = path.charAt(0) === "/";
    const trailing = path.charAt(path.length - 1) === "/";
    const kept = [];
    for (const part of segments(path)) {
        if (part === "" || part === ".") continue;
        if (part === ".." && kept.length > 0 && kept[kept.length - 1] !== "..") kept.pop();
        else if (part !== ".." || !absolute) kept.push(part);
    }
    let result = absolute ? "/" : "";
    for (let index = 0; index < kept.length; index++) result += (index > 0 ? "/" : "") + kept[index];
    if (result.length === 0) return absolute ? "/" : ".";
    return trailing && result !== "/" ? result + "/" : result;
}

export function join(a0, a1, a2, a3, a4, a5, a6, a7) {
    const parts = [a0, a1, a2, a3, a4, a5, a6, a7];
    let joined = "";
    for (const part of parts) {
        if (part === undefined) continue;
        if (typeof part !== "string") throw new TypeError("The \"path\" argument must be of type string");
        if (part.length > 0) joined = joined.length > 0 ? joined + "/" + part : part;
    }
    return normalize(joined);
}

export function isAbsolute(path) {
    return path.charAt(0) === "/";
}

export function resolve(a0, a1, a2, a3, a4, a5, a6, a7) {
    const parts = [a0, a1, a2, a3, a4, a5, a6, a7];
    let resolved = "";
    for (const part of parts) {
        if (part === undefined || part.length === 0) continue;
        resolved = isAbsolute(part) ? part : resolved + "/" + part;
    }
    const result = normalize("/" + resolved);
    return result.length > 1 && result.charAt(result.length - 1) === "/" ? result.substring(0, result.length - 1) : result;
}

function trimTrailing(path) {
    let end = path.length;
    while (end > 1 && path.charAt(end - 1) === "/") end--;
    return path.substring(0, end);
}

export function dirname(path) {
    const trimmed = trimTrailing(path);
    const slash = trimmed.lastIndexOf("/");
    if (slash < 0) return ".";
    return slash === 0 ? "/" : trimmed.substring(0, slash);
}

export function basename(path, extension) {
    const trimmed = trimTrailing(path);
    const name = trimmed.substring(trimmed.lastIndexOf("/") + 1);
    if (extension !== undefined && name !== extension && name.endsWith(extension))
        return name.substring(0, name.length - extension.length);
    return name;
}

export function extname(path) {
    const name = basename(path);
    const dot = name.lastIndexOf(".");
    return dot <= 0 ? "" : name.substring(dot);
}

export function relative(from, to) {
    const source = segments(resolve(from));
    const target = segments(resolve(to));
    let common = 0;
    while (common < source.length && common < target.length && source[common] === target[common]) common++;
    let result = "";
    for (let index = common; index < source.length; index++)
        if (source[index] !== "") result += (result.length > 0 ? "/" : "") + "..";
    for (let index = common; index < target.length; index++)
        if (target[index] !== "") result += (result.length > 0 ? "/" : "") + target[index];
    return result;
}

export function parse(path) {
    const base = basename(path);
    const ext = extname(path);
    const dir = path.lastIndexOf("/") < 0 ? "" : dirname(path);
    return {root: isAbsolute(path) ? "/" : "", dir, base, ext, name: base.substring(0, base.length - ext.length)};
}

export function format(parts) {
    const base = parts.base !== undefined ? parts.base : (parts.name || "") + (parts.ext || "");
    const dir = parts.dir !== undefined ? parts.dir : parts.root || "";
    if (dir.length === 0) return base;
    return dir === parts.root ? dir + base : dir + "/" + base;
}

// The module whole, for programs that import it as a default; posix is the
// same functions, as on a POSIX host.
const path = {sep, delimiter, normalize, join, isAbsolute, resolve, dirname, basename, extname,
    relative, parse, format};
path.posix = path;
export const posix = path;
export default path;
