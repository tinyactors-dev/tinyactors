// Following a watchable from the value its watch acquired: Chord's own followers (the active language and theme) apply
// that value, then each later one, with the watch released when the follower stops or its first apply throws.
/**
 * Calls `apply` with the value `source`'s watch acquired (its calls bring only later changes), then with each new value,
 * until `context` aborts; a `failed` call applies nothing (the last value stays). Applies nothing when `context` aborted
 * while the watch was made; rejects when the watch cannot be made or started, and with the error of a first `apply`
 * that throws, the watch then stopped.
 */
export async function followValue(source, apply, context) {
    const watch = await source.watch(context);
    if (context.abortSignal?.aborted)
        return;
    // Started before the first `apply`, which may abort `context` (a writer stopping its follower): `start` never calls
    // inline, so the acquired value still comes first.
    watch.start(async (call) => {
        if (call.kind === "value")
            apply(call.value);
    });
    try {
        apply(watch.value);
    }
    catch (error) {
        // The caller gets the error and no follower to stop: the watch this call made ends here.
        void watch.stop();
        throw error;
    }
}
//# sourceMappingURL=follow.js.map