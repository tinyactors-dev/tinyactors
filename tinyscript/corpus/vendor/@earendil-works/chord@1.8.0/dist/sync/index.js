// Session sync over a store's outbox (`@earendil-works/chord/sync`, experimental). Portable: the remote and the host's
// sync state are interfaces, and the directory-backed ones take their file operations (`SyncFileSystem`).
export { decodeBatch, decodeBatchLines, decodeSnapshot, encodeBatch, encodeSnapshot, } from "./batch.js";
export { APPLY_BYTES, BATCH_BYTES, FlushScheduler, foldSession, OutboxUnavailableError, pullSession, readOutbox, storeHead, UnsyncedCommitsError, uploadSession, } from "./client.js";
export { checkSessionId, FileSystemSyncRemote } from "./filesystem.js";
export { decodeLogLine, encodeLogLine, LOG_VERSION, LogFormatError } from "./lines.js";
export { HistoryUnavailableError, LOG_START, remoteHead, remoteHistory, SYNC_PROTOCOL, } from "./remote.js";
export { FileSyncStateStore } from "./state.js";
//# sourceMappingURL=index.js.map