// The file operations the directory-backed sync pieces need, as an interface: any environment that has them (Node,
// a container, a remote host) can back a sync remote or the host's sync state. Shaped as Pi Durable's `FileSystem`
// (`@earendil-works/pi-durable/env`), so its environments pass as they are.
/** Whether `result` failed because the file or directory is missing. */
export function isNotFound(result) {
    return !result.ok && result.error.code === "not_found";
}
/** The value of `result`; its error thrown when it failed. */
export function unwrap(result) {
    if (!result.ok)
        throw result.error;
    return result.value;
}
//# sourceMappingURL=files.js.map