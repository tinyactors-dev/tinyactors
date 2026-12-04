import { c as assertAgentLogEntry, ft as AgentError, p as forkEventLog } from "./event-log-DVFZtFQo.mjs";
// src/event-log-store.ts
var AgentEventLogConflictError = class extends AgentError {
	threadId;
	expectedIndex;
	actualIndex;
	constructor(threadId, expectedIndex, actualIndex) {
		super("event-log-conflict", `AgentEventLogStore.append: index conflict on thread "${threadId}": expected index ${expectedIndex} but found ${actualIndex} — a concurrent writer won.`);
		this.name = "AgentEventLogConflictError";
		this.threadId = threadId;
		this.expectedIndex = expectedIndex;
		this.actualIndex = actualIndex;
	}
};
function createInMemoryEventLogStore() {
	const threads = /* @__PURE__ */ new Map();
	const clone = (value) => structuredClone(value);
	return {
		async append({ threadId, expectedIndex, entries }) {
			for (const entry of entries) assertAgentLogEntry(entry);
			for (let i = 0; i < entries.length; i++) if (entries[i].index !== expectedIndex + i) throw new Error(`AgentEventLogStore.append: entry.index (${entries[i].index}) must be contiguous from expectedIndex (${expectedIndex}); expected ${expectedIndex + i} at position ${i} on thread "${threadId}".`);
			const list = threads.get(threadId);
			const length = list ? list.length : 0;
			if (length !== expectedIndex) throw new AgentEventLogConflictError(threadId, expectedIndex, length);
			const ids = new Set((list ?? []).map((entry) => entry.id));
			for (const entry of entries) {
				if (ids.has(entry.id)) throw new Error(`AgentEventLogStore.append: duplicate event id "${entry.id}" in thread "${threadId}".`);
				ids.add(entry.id);
			}
			const cloned = entries.map((entry) => clone(entry));
			if (list) for (const entry of cloned) list.push(entry);
			else threads.set(threadId, cloned);
		},
		async read(threadId, options) {
			const list = threads.get(threadId) ?? [];
			const from = options?.from ?? 0;
			return list.slice(from).map((entry) => clone(entry));
		},
		async length(threadId) {
			return threads.get(threadId)?.length ?? 0;
		},
		async fork({ threadId, newThreadId, upToIndex }) {
			if ((threads.get(newThreadId)?.length ?? 0) > 0) throw new Error(`AgentEventLogStore.fork: newThreadId "${newThreadId}" already has entries.`);
			const source = threads.get(threadId);
			if (!source) throw new Error(`AgentEventLogStore.fork: unknown source thread "${threadId}".`);
			const upTo = upToIndex ?? source.length;
			if (!Number.isInteger(upTo) || upTo < 1 || upTo > source.length) throw new Error(`AgentEventLogStore.fork: upToIndex must be an integer in [1, ${source.length}] on thread "${threadId}"; got ${String(upTo)}.`);
			threads.set(newThreadId, forkEventLog(source, upTo).map((entry) => clone(entry)));
		},
		async listThreads(options = {}) {
			const { prefix = "", limit, cursor } = options;
			if (limit !== void 0 && (!Number.isInteger(limit) || limit < 1)) throw new Error(`AgentEventLogStore.listThreads: limit must be a positive integer; got ${String(limit)}.`);
			const ids = [...threads].filter(([id, list]) => list.length > 0 && id.startsWith(prefix)).map(([id]) => id).filter((id) => cursor === void 0 || id > cursor).sort((a, b) => a < b ? -1 : a > b ? 1 : 0);
			if (limit === void 0 || ids.length <= limit) return { threadIds: ids };
			const page = ids.slice(0, limit);
			return {
				threadIds: page,
				cursor: page[page.length - 1]
			};
		}
	};
}
export { createInMemoryEventLogStore as n, AgentEventLogConflictError as t };
