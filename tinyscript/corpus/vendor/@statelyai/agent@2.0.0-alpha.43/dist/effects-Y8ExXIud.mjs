import { C as restoreMachineSnapshot, F as getCallUsage, G as getRegisteredAgentExecutionOptions, H as responseMessagesOf, I as isTextLogic, K as isUnboundPlaceholder, L as normalizeGeneratorResult, N as getCallFinishReason, P as getCallModelCalls, S as AGENT_USAGE_EVENT_TYPE, U as executorBoundLogics, X as findNonSerializableContextPaths, _ as getUsageFromEvents, b as replay, ct as canonicalJson, d as createReplayEntry, dt as isRecord, f as foldLog, ft as AgentError, g as getSnapshotStateHash, h as getLogExecutionId, l as assertJsonSerializable, o as agentCallOccurrence, r as AgentMachineVersionMismatchError, rt as resolveMachineVersion, s as agentCallSite, st as validateSchemaSync, u as canonicalEventJson, ut as isPlainObject, v as initEntry, w as ACT_ACTOR, x as validateReplayEntries } from "./event-log-DVFZtFQo.mjs";
import { _ as matchesHandlerDescriptor, a as createDecisionRequest, f as getAcceptedEvents, h as isEventPattern, l as resolveAllowedEventTypes, m as getHumanEventTypes, n as acceptedDecisionOptions, p as getActEvents, s as isDecisionLogic, t as AgentDecisionExhaustedError, u as resolveDecision } from "./decision-CqtqNaS8.mjs";
import { i as isActLogic, t as ACT_STATE_EXITED } from "./act-CnlYWEfA.mjs";
import { t as AgentEventLogConflictError } from "./event-log-store-DczHtpiB.mjs";
import { t as resolveMachineInput } from "./machine-input-DOrar1cE.mjs";
import { createAsyncLogic, deliverEvent, getNextTransitions, isMachineSnapshot, stopActor, terminateActor, transition } from "xstate";
import { createDurable } from "xstate/durable";
// src/decide-next.ts
async function decideNext(snapshot, options) {
	const patterns = typeof options.allowedEvents === "string" ? [options.allowedEvents] : options.allowedEvents;
	const schemas = snapshot.machine.schemas?.events;
	const candidates = getAcceptedEvents(snapshot, {
		events: schemas,
		eventTypes: patterns
	}).filter((event) => !isEventPattern(event.type));
	const humanEventTypes = getHumanEventTypes(snapshot);
	const events = candidates.filter((event) => !humanEventTypes.has(event.type));
	const payloads = options.payloads?.(snapshot) ?? {};
	const accepted = [];
	const withheld = [];
	for (const { type } of candidates) for (const payload of payloads[type] ?? [{}]) {
		const event = {
			...payload,
			type
		};
		(!humanEventTypes.has(type) && safeCan(snapshot, event) ? accepted : withheld).push(event);
	}
	const offered = accepted.map((event) => ({
		event,
		description: describeOption(snapshot, event, schemas?.[event.type], options.lookahead)
	}));
	const request = createDecisionRequest({
		name: options.name ?? "decideNext",
		model: options.model,
		system: options.system,
		prompt: options.prompt,
		input: {
			value: snapshot.value,
			context: snapshot.context
		},
		...options.metadata !== void 0 ? { metadata: options.metadata } : {},
		events,
		options: offered,
		withheld
	});
	if (offered.length === 0) return {
		event: null,
		attempts: [],
		request,
		withheld
	};
	let attempts = [];
	return {
		event: await resolveDecision(request, { decide: (attemptRequest, info) => {
			attempts = attemptRequest.attempts;
			return options.decide(attemptRequest, info);
		} }, {
			maxRetries: options.maxRetries,
			signal: options.signal,
			canTake: (chosen) => safeCan(snapshot, chosen),
			...options.callKey !== void 0 ? { callKey: options.callKey } : {}
		}),
		attempts,
		request,
		withheld
	};
}
function safeCan(snapshot, event) {
	try {
		return snapshot.can(event);
	} catch {
		return false;
	}
}
function describeOption(snapshot, event, schema, lookahead) {
	const routed = getNextTransitions(snapshot).filter((candidate) => candidate.eventType !== "*" && matchesHandlerDescriptor(event.type, candidate.eventType));
	const first = routed[0];
	const fromSource = routed.filter((candidate) => candidate.source === first?.source);
	const exact = fromSource.filter((candidate) => candidate.eventType === event.type);
	const what = (exact.length > 0 ? exact : fromSource).find((candidate) => candidate.description)?.description ?? schemaDescription(schema) ?? event.type;
	const fields = Object.entries(event).filter(([key]) => key !== "type").map(([key, value]) => `${key}: ${short(value)}`);
	const base = fields.length ? `${what} (${fields.join("; ")})` : what;
	const effect = lookahead ? describeEffect(snapshot, event, lookahead === true ? void 0 : lookahead) : void 0;
	return effect ? `${base}. Then: ${effect}` : base;
}
function schemaDescription(schema) {
	if (!schema) return void 0;
	const direct = schema.description;
	if (typeof direct === "string") return direct;
	try {
		const json = schema["~standard"].jsonSchema?.input?.({ target: "draft-2020-12" });
		return isRecord(json) && typeof json.description === "string" ? json.description : void 0;
	} catch {
		return;
	}
}
function describeEffect(snapshot, event, keys) {
	let next;
	try {
		[next] = transition(snapshot.machine, snapshot, event);
	} catch {
		return;
	}
	const changes = snapshotChanges(snapshot, next, keys).map(({ key, before, after }) => `${key}: ${short(before, EFFECT_MAX_LENGTH)} → ${short(after, EFFECT_MAX_LENGTH)}`);
	return changes.length ? changes.join("; ") : "nothing changes";
}
const EFFECT_MAX_LENGTH = 120;
function snapshotChanges(before, after, keys) {
	const changes = [];
	if (canonicalEventJson(before.value) !== canonicalEventJson(after.value)) changes.push({
		key: "state",
		before: before.value,
		after: after.value,
		isState: true
	});
	const from = isRecord(before.context) ? before.context : {};
	const to = isRecord(after.context) ? after.context : {};
	for (const key of keys ?? /* @__PURE__ */ new Set([...Object.keys(from), ...Object.keys(to)])) if (canonicalEventJson(from[key]) !== canonicalEventJson(to[key])) changes.push({
		key,
		before: from[key],
		after: to[key]
	});
	return changes;
}
function describeSnapshotDelta(before, after) {
	const delta = {};
	for (const change of snapshotChanges(before, after)) {
		const value = short(change.after, 1e400).length > EFFECT_MAX_LENGTH ? short(change.after, EFFECT_MAX_LENGTH) : change.after;
		if (change.isState) delta.state = value;
		else (delta.changed ??= {})[change.key] = value;
	}
	return delta;
}
function short(value, max = 60) {
	let text;
	try {
		text = value === void 0 ? "(none)" : JSON.stringify(value) ?? String(value);
	} catch {
		text = String(value);
	}
	return text.length > max ? `${text.slice(0, max - 1)}…` : text;
}
// src/internal/stable-inspection.ts
const stableInspections = /* @__PURE__ */ new WeakSet();
function isStableInspection(inspect) {
	return typeof inspect === "function" && stableInspections.has(inspect);
}
function actorPath(ref) {
	const ids = [];
	let current = ref;
	while (isRecord(current)) {
		ids.unshift(current["id"]);
		current = current["_parent"];
	}
	return JSON.stringify(ids);
}
function persistedChildPaths(persisted, prefix = [], paths = /* @__PURE__ */ new Set()) {
	const children = isRecord(persisted) ? persisted["children"] : void 0;
	if (!isRecord(children)) return paths;
	for (const [id, child] of Object.entries(children)) {
		const path = [...prefix, id];
		paths.add(JSON.stringify(path));
		persistedChildPaths(isRecord(child) ? child["snapshot"] : void 0, path, paths);
	}
	return paths;
}
function stableInspection(inspect) {
	const handles = /* @__PURE__ */ new Map();
	const announced = /* @__PURE__ */ new Set();
	const snapshots = /* @__PURE__ */ new WeakMap();
	const aliases = /* @__PURE__ */ new Map();
	const live = /* @__PURE__ */ new Map();
	const stopped = /* @__PURE__ */ new Map();
	let carried = /* @__PURE__ */ new Map();
	const stableSnapshot = (snapshot) => {
		if (!isRecord(snapshot) || !isRecord(snapshot["children"])) return snapshot;
		const cached = snapshots.get(snapshot);
		if (cached) return cached;
		const copy = Object.create(Object.getPrototypeOf(snapshot), Object.getOwnPropertyDescriptors(snapshot));
		copy["children"] = Object.fromEntries(Object.entries(snapshot["children"]).map(([id, child]) => [id, stable(child)]));
		snapshots.set(snapshot, copy);
		return copy;
	};
	const stable = (ref, adopt = false) => {
		if (!isRecord(ref) || typeof ref["sessionId"] !== "string") return ref;
		const sessionId = aliases.get(ref["sessionId"]) ?? ref["sessionId"];
		const known = handles.get(sessionId);
		if (known) {
			if (adopt) known.latest = ref;
			return known.handle;
		}
		const entry = {
			latest: ref,
			handle: ref
		};
		entry.handle = new Proxy(ref, {
			get(_target, key) {
				const value = Reflect.get(entry.latest, key, entry.latest);
				if (key === "_parent") return stable(value);
				if (key === "ref") return entry.handle;
				if (key === "sessionId") return sessionId;
				if (key === "getSnapshot") return () => stableSnapshot(entry.latest.getSnapshot());
				if (key === "_snapshot") return stableSnapshot(value);
				if (key === "options" && isRecord(value) && value["parent"] !== void 0) return {
					...value,
					parent: stable(value["parent"])
				};
				return typeof value === "function" ? value.bind(entry.latest) : value;
			},
			has: (_target, key) => key in entry.latest
		});
		handles.set(sessionId, entry);
		return entry.handle;
	};
	const stableInspect = ((event) => {
		const raw = event;
		const actorRef = raw["actorRef"];
		const rawSessionId = isRecord(actorRef) ? actorRef["sessionId"] : void 0;
		if (raw["type"] === "@xstate.actor" && typeof rawSessionId === "string") {
			const path = actorPath(actorRef);
			const previous = carried.get(path);
			if (previous !== void 0 && previous !== rawSessionId) {
				carried.delete(path);
				aliases.set(rawSessionId, previous);
			}
			const sessionId = aliases.get(rawSessionId) ?? rawSessionId;
			live.set(sessionId, path);
			if (announced.has(sessionId)) {
				stable(actorRef, true);
				return;
			}
			announced.add(sessionId);
		}
		if (typeof rawSessionId === "string" && isRecord(raw["snapshot"])) {
			const status = raw["snapshot"]["status"];
			if (status !== void 0 && status !== "active") {
				const sessionId = aliases.get(rawSessionId) ?? rawSessionId;
				const path = live.get(sessionId);
				live.delete(sessionId);
				if (status === "stopped" && path !== void 0) stopped.set(sessionId, path);
			}
		}
		const next = {
			...raw,
			actorRef: stable(actorRef, true)
		};
		if (raw["snapshot"] !== void 0) next["snapshot"] = stableSnapshot(raw["snapshot"]);
		if (Array.isArray(raw["sent"])) next["sent"] = raw["sent"].map((sent) => isRecord(sent) && sent["targetRef"] !== void 0 ? {
			...sent,
			targetRef: stable(sent["targetRef"])
		} : sent);
		for (const key of [
			"parentRef",
			"sourceRef",
			"targetRef"
		]) if (raw[key] !== void 0) next[key] = stable(raw[key]);
		inspect(next);
	});
	stableInspect.endPass = (persisted) => {
		const kept = persistedChildPaths(persisted);
		const root = [...live.values(), ...stopped.values()].find((path) => JSON.parse(path).length === 1);
		const rootId = root === void 0 ? void 0 : JSON.parse(root)[0];
		const carriedStopped = [...stopped].filter(([, path]) => {
			const [id, ...rest] = JSON.parse(path);
			return id === rootId && kept.has(JSON.stringify(rest));
		});
		stopped.clear();
		carried = new Map([...live, ...carriedStopped].map(([sessionId, path]) => [path, sessionId]));
	};
	stableInspections.add(stableInspect);
	return stableInspect;
}
// src/run-agent.ts
var AgentSnapshotDivergedError = class extends AgentError {
	expected;
	actual;
	logIndex;
	constructor(expected, actual, logIndex) {
		super("snapshot-diverged", `createAgentRuntime: the resume snapshot disagrees with the event log at index ${logIndex}: the log replays to state hash '${expected}', the snapshot hashes '${actual}'.`);
		this.expected = expected;
		this.actual = actual;
		this.logIndex = logIndex;
		this.name = "AgentSnapshotDivergedError";
	}
};
var AgentSnapshotInvalidError = class extends AgentError {
	stateNodeId;
	constructor(message, options = {}) {
		super("snapshot-invalid", `createAgentRuntime: ${message}`, { cause: options.cause });
		this.name = "AgentSnapshotInvalidError";
		if (options.stateNodeId !== void 0) this.stateNodeId = options.stateNodeId;
	}
};
function assertRestorableSnapshot(machine, persisted) {
	let snapshot;
	try {
		snapshot = restoreMachineSnapshot(machine, persisted);
	} catch {
		return;
	}
	if (snapshot.status !== "active") return;
	const checks = [{ schema: machine.schemas?.context }, ...snapshot.nodes.filter((node) => node !== machine.root).map((node) => ({
		schema: node.schemas?.context,
		stateNodeId: node.id
	}))];
	for (const { schema, stateNodeId } of checks) {
		if (schema === void 0) continue;
		const result = schema["~standard"].validate(snapshot.context);
		if (result instanceof Promise) {
			result.catch(() => {});
			continue;
		}
		if (!result.issues) continue;
		throw new AgentSnapshotInvalidError(`the resume snapshot's context does not match ${stateNodeId === void 0 ? "the machine's" : `state '${stateNodeId}''s`} context schema: ${result.issues.map((issue) => issue.message).join(", ")}`, {
			...stateNodeId !== void 0 ? { stateNodeId } : {},
			cause: result.issues
		});
	}
}
function hashResumeSnapshot(snapshot) {
	if (snapshot !== null && typeof snapshot === "object" && "agentMeta" in snapshot) {
		const rest = {};
		for (const [key, value] of Object.entries(snapshot)) if (key !== "agentMeta") rest[key] = value;
		return getSnapshotStateHash(rest);
	}
	return getSnapshotStateHash(snapshot);
}
function carryTimerStarts(from, to) {
	const timersOf = (snapshot) => snapshot?.timers ?? [];
	const identity = ({ occurrence: _o, scheduledAt: _s, ...timer }) => canonicalEventJson(timer);
	const starts = new Map(timersOf(from).map((timer) => [identity(timer), timer.scheduledAt]));
	for (const timer of timersOf(to)) {
		const scheduledAt = starts.get(identity(timer));
		if (scheduledAt !== void 0) timer.scheduledAt = scheduledAt;
	}
	const childrenOf = (snapshot) => snapshot?.children ?? {};
	const fromChildren = childrenOf(from);
	for (const [key, child] of Object.entries(childrenOf(to))) if (child?.snapshot !== void 0) carryTimerStarts(fromChildren[key]?.snapshot, child.snapshot);
}
function readAgentMeta(snapshot) {
	const meta = snapshot?.agentMeta;
	return meta !== null && typeof meta === "object" ? meta : void 0;
}
const TRACE_ENVELOPE_KEYS = [
	"schemaVersion",
	"runId",
	"seq",
	"timestamp",
	"machineId",
	"machineVersion",
	"type",
	"status",
	"cause",
	"reasoning",
	"finishReason",
	"chunk"
];
function toJsonValue(value, ancestors = []) {
	if (value === null) return null;
	const type = typeof value;
	if (type === "string" || type === "boolean") return value;
	if (type === "number") return Number.isFinite(value) ? value : null;
	if (type === "bigint") return value.toString();
	if (type !== "object") return;
	const object = value;
	if (ancestors.includes(object)) return;
	const nextAncestors = [...ancestors, object];
	if (object instanceof Error) {
		const serialized = {
			name: object.name,
			message: object.message
		};
		if (typeof object.stack === "string") serialized.stack = object.stack;
		const code = object.code;
		if (typeof code === "string") serialized.code = code;
		const cause = toJsonValue(object.cause, nextAncestors);
		if (cause !== void 0) serialized.cause = cause;
		return serialized;
	}
	const toJSON = object.toJSON;
	if (typeof toJSON === "function") return toJsonValue(toJSON.call(object), nextAncestors);
	if (Array.isArray(object)) return object.map((item) => toJsonValue(item, nextAncestors) ?? null);
	const out = {};
	for (const [key, item] of Object.entries(object)) {
		const serializedItem = toJsonValue(item, nextAncestors);
		if (serializedItem !== void 0) out[key] = serializedItem;
	}
	return out;
}
function serializeTraceEvent(event, options = {}) {
	const out = {};
	for (const [key, value] of Object.entries(event)) {
		if (key === "raw" && !options.includeRaw) continue;
		if (TRACE_ENVELOPE_KEYS.includes(key)) {
			if (value !== void 0) out[key] = value;
			continue;
		}
		const serialized = toJsonValue(value, []);
		if (serialized !== void 0) out[key] = serialized;
	}
	return out;
}
let nextRunAgentTraceId = 1;
var AgentMaxModelCallsExceededError = class extends AgentError {
	maxModelCalls;
	constructor(maxModelCalls) {
		super("max-model-calls", `The run exceeded maxModelCalls (${maxModelCalls}). Raise the budget, or handle it in the invoke's onError (error.code === 'max-model-calls').`);
		this.name = "AgentMaxModelCallsExceededError";
		this.maxModelCalls = maxModelCalls;
	}
};
function wrapsDecisionExhausted(error) {
	let current = error;
	for (let depth = 0; depth < 10 && current != null; depth++) {
		if (current instanceof AgentDecisionExhaustedError) return true;
		current = current.cause;
	}
	return false;
}
function collectConfiguredInvokeSrcs(stateConfig, stateName, out) {
	if (!stateConfig) return;
	const invokes = stateConfig.invoke === void 0 ? [] : Array.isArray(stateConfig.invoke) ? stateConfig.invoke : [stateConfig.invoke];
	for (const invokeConfig of invokes) {
		const src = invokeConfig?.src;
		if (typeof src === "string" || src && typeof src === "object") out.push({
			stateName,
			src
		});
	}
	for (const [childName, childConfig] of Object.entries(stateConfig.states ?? {})) collectConfiguredInvokeSrcs(childConfig, `${stateName}.${childName}`, out);
}
function isStateMachineLogic(logic) {
	return !!logic && typeof logic === "object" && "config" in logic && "root" in logic && typeof logic.provide === "function" && typeof logic.sources === "object" && !!logic.sources?.actors;
}
function assertBindable(machine, effectiveSources, executors) {
	assertMachineBindable(machine, effectiveSources, executors, {
		isChild: false,
		childPath: "",
		rebindable: true,
		visited: /* @__PURE__ */ new Set([machine])
	});
}
function assertMachineBindable(machine, effectiveSources, executors, ctx) {
	const invokes = [];
	collectConfiguredInvokeSrcs(machine.config, machine.config.id ?? "(root)", invokes);
	const where = ctx.isChild ? `child machine '${ctx.childPath}' state` : "state";
	for (const { stateName, src } of invokes) {
		if (typeof src !== "string") {
			if (isStateMachineLogic(src)) {
				assertChildMachineBindable(src, src, stateName, executors, ctx);
				continue;
			}
			if ((isTextLogic(src) || isDecisionLogic(src)) && !executorBoundLogics.has(src)) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes a direct-object actor logic (kind: '${src.kind}'). Direct-object invoke srcs cannot be rebound by the agent runtime — either call '.withExecutor(...)' on the logic before invoking it, or register it as a string-keyed actor source instead (machine.provide({ actors: { name: logic } })) and invoke it by name.`);
			continue;
		}
		const logic = effectiveSources[src];
		if (logic === void 0) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes unregistered actor source '${src}'. Provide it via machine.provide({ actors: { '${src}': ... } }) or createAgentRuntime(machine, { actors: { '${src}': ... } }).`);
		if (isStateMachineLogic(logic)) {
			assertChildMachineBindable(logic, src, stateName, executors, ctx);
			continue;
		}
		if (isActLogic(logic)) {
			if (!ctx.rebindable) throw unrebindableChildRequestError(ctx.childPath, stateName, src, "text");
			if (!executors.generateText) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes '${src}' but no 'generateText' executor was provided to createAgentRuntime(...).`);
			continue;
		}
		if (isDecisionLogic(logic)) {
			if (executorBoundLogics.has(logic)) continue;
			if (!ctx.rebindable) throw unrebindableChildRequestError(ctx.childPath, stateName, src, "decision");
			if (!executors.decide) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes decision source '${src}' but no 'decide' executor was provided to createAgentRuntime(...).`);
			continue;
		}
		if (isTextLogic(logic)) {
			if (executorBoundLogics.has(logic)) continue;
			if (!ctx.rebindable) throw unrebindableChildRequestError(ctx.childPath, stateName, src, logic.mode === "stream" ? "streaming text" : "text");
			if (logic.mode === "stream" && !executors.streamText) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes streaming text source '${src}' but no 'streamText' executor was provided to createAgentRuntime(...).`);
			if (logic.mode !== "stream" && !executors.generateText) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes text source '${src}' but no 'generateText' executor was provided to createAgentRuntime(...).`);
			continue;
		}
		if (isUnboundPlaceholder(logic)) throw new Error(`createAgentRuntime: ${where} '${stateName}' invokes actor source '${src}', which has no host execution. Provide it via machine.provide({ actors: { '${src}': ... } }) or createAgentRuntime(machine, { actors: { '${src}': ... } }).`);
	}
}
function assertChildMachineBindable(childMachine, childSrc, stateName, executors, ctx) {
	if (ctx.visited.has(childMachine)) return;
	const childName = typeof childSrc === "string" ? childSrc : childMachine.config.id ?? "(child machine)";
	const childPath = ctx.childPath ? `${ctx.childPath} > ${childName}` : childName;
	assertMachineBindable(childMachine, childMachine.sources.actors, executors, {
		isChild: true,
		childPath,
		rebindable: ctx.rebindable && typeof childSrc === "string",
		visited: /* @__PURE__ */ new Set([...ctx.visited, childMachine])
	});
}
function unrebindableChildRequestError(childPath, stateName, requestSrc, kind) {
	return /* @__PURE__ */ new Error(`createAgentRuntime: child machine '${childPath}' (state '${stateName}') invokes ${kind} source '${requestSrc}', which has no host execution and is reached through a direct-object invoke src that the agent runtime cannot rebind. Requests reached through string-keyed actor sources inherit the agent runtime's generateText/streamText/decide executors automatically; a direct-object child machine does not. Either bind the request with its own executor (requestLogic.withExecutor(...)), or register the child as a string-keyed actor source (machine.provide({ actors: { <child>: childMachine } })) and invoke it by name.`);
}
function declaresUsageTransition(snapshot) {
	return getNextTransitions(snapshot).some((transition) => transition.eventType === "@agent.usage" || transition.eventType === "*");
}
function observe(name, call) {
	try {
		call();
	} catch (error) {
		console.error(`@statelyai/agent: ${name} threw; the run continues.`, error);
	}
}
function createTraceDispatch(sinks) {
	return (payload, self) => {
		switch (payload.type) {
			case "stream.chunk":
				observe("onTrace", () => sinks.onTrace?.(payload, self));
				observe("onChunk", () => sinks.onChunk?.(payload.chunk, { request: payload.request }));
				return;
			case "request.end":
				observe("onResult", () => sinks.onResult?.(payload.request, {
					result: payload.output,
					raw: payload.raw
				}));
				observe("onTrace", () => sinks.onTrace?.(payload, self));
				return;
			case "machine.transition":
				observe("onTrace", () => sinks.onTrace?.(payload, self));
				observe("onTransition", () => sinks.onTransition?.(payload.snapshot, payload.event));
				return;
			default: observe("onTrace", () => sinks.onTrace?.(payload, self));
		}
	};
}
function selfIdAndSrc(self) {
	return {
		id: typeof self?.id === "string" ? self.id : "",
		src: typeof self?.src === "string" ? self.src : ""
	};
}
function actorPathOf(actor) {
	const path = [];
	for (let at = actor; at?._parent !== void 0; at = at._parent) {
		if (typeof at.id !== "string") return [];
		path.unshift(at.id);
	}
	return path;
}
function isChildRequest(self) {
	return (self?._parent)?._parent !== void 0;
}
function invokingActorOf(self, runCtx) {
	const parent = self?._parent;
	if (parent !== void 0 && isChildRequest(self)) return parent;
	return runCtx.actorHolder.actorRef ?? parent;
}
function bindTextLogic(logic, runCtx) {
	return logic.withExecutor(({ request: rawRequest, self: selfArg, signal }) => {
		const self = selfArg;
		const { id, src } = selfIdAndSrc(self);
		const request = {
			...rawRequest,
			name: rawRequest.name ?? (src !== "" && src !== "agent.generateText" && src !== "agent.streamText" ? src : id || src)
		};
		return runTextRequest(runCtx, logic.mode, request, self, signal);
	});
}
async function runTextRequest(runCtx, mode, request, self, signal) {
	const { id, src } = selfIdAndSrc(self);
	const executor = mode === "stream" ? runCtx.streamText : runCtx.generateText;
	if (!executor) throw new Error(`No '${mode === "stream" ? "streamText" : "generateText"}' executor provided.`);
	const requestWithTools = {
		...request,
		tools: request.tools ?? {}
	};
	const agentRequest = {
		kind: "text",
		id,
		src,
		mode,
		input: request,
		tools: requestWithTools.tools,
		events: []
	};
	runCtx.consumeModelCall();
	runCtx.emitTrace?.({
		type: "request.start",
		request: agentRequest
	}, self);
	const callKey = id !== "" ? runCtx.callKey?.(id, self) : void 0;
	const recordUsage = (usage) => runCtx.recordUsage?.(usage, {
		kind: "text",
		...id !== "" ? { id } : {},
		...src !== "" ? { src } : {},
		model: request.model,
		...request.name !== void 0 ? { name: request.name } : {},
		...callKey !== void 0 ? { callKey } : {}
	}, self);
	try {
		await runCtx.awaitJournal?.();
		signal.throwIfAborted();
		const raw = await executor(requestWithTools, {
			onChunk: (chunk) => {
				runCtx.emitTrace?.({
					type: "stream.chunk",
					request: agentRequest,
					chunk
				}, self);
			},
			signal,
			...runCtx.runId !== void 0 ? { runId: runCtx.runId } : {},
			...id !== "" ? { requestId: id } : {},
			...callKey !== void 0 ? { callKey } : {}
		});
		const output = await normalizeGeneratorResult(raw, id);
		const rawReasoning = raw?.reasoning;
		const reasoning = typeof rawReasoning === "string" ? rawReasoning : void 0;
		runCtx.countModelCalls?.(getCallModelCalls(raw) - 1);
		const usage = getCallUsage(raw);
		const finishReason = getCallFinishReason(raw);
		if (usage) recordUsage(usage);
		runCtx.emitTrace?.({
			type: "request.end",
			request: agentRequest,
			output,
			raw,
			...reasoning !== void 0 ? { reasoning } : {},
			...usage !== void 0 ? { usage } : {},
			...finishReason !== void 0 ? { finishReason } : {}
		}, self);
		return {
			result: output,
			messages: responseMessagesOf(raw)
		};
	} catch (error) {
		runCtx.countModelCalls?.(getCallModelCalls(error) - 1);
		const usage = getCallUsage(error);
		if (usage) recordUsage(usage);
		runCtx.emitTrace?.({
			type: "request.error",
			request: agentRequest,
			error
		}, self);
		throw error;
	}
}
function bindActLogic(runCtx) {
	const logic = createAsyncLogic({ run: async ({ input, signal, self: selfArg }) => {
		const self = selfArg;
		const { id, src } = selfIdAndSrc(self);
		await Promise.resolve();
		const actorRef = invokingActorOf(self, runCtx);
		if (!actorRef) throw new Error(`'${ACT_ACTOR}' needs the invoking actor's snapshot.`);
		const awaitDelivery = !isChildRequest(self) && actorRef === runCtx.actorHolder.actorRef ? runCtx.awaitDelivery : void 0;
		const snapshot = actorRef.getSnapshot();
		const events = getActEvents(snapshot, id, {
			schemas: runCtx.schemas,
			eventTypes: resolveAllowedEventTypes(input.allowedEvents, input)
		});
		const loop = new AbortController();
		const exited = () => signal.aborted || loop.signal.aborted;
		if (signal.aborted) loop.abort(signal.reason);
		else signal.addEventListener("abort", () => loop.abort(signal.reason), { once: true });
		const callEvent = async (type, schema, args) => {
			if (exited()) return ACT_STATE_EXITED;
			let payload = isPlainObject(args) ? { ...args } : {};
			delete payload.type;
			if (schema) try {
				payload = validateSchemaSync(schema, payload);
			} catch (error) {
				return `'${type}' payload failed validation: ${error instanceof Error ? error.message : String(error)}`;
			}
			const event = {
				...payload,
				type
			};
			const before = actorRef.getSnapshot();
			let accepted;
			try {
				accepted = !getHumanEventTypes(before, runCtx.schemas?.events).has(type) && before.can(event);
			} catch {
				accepted = false;
			}
			if (!accepted) return `'${type}' is not allowed in state ${JSON.stringify(before.value)}`;
			const delivered = awaitDelivery?.(event);
			actorRef.send(event);
			await delivered;
			await Promise.resolve();
			const delta = describeSnapshotDelta(before, actorRef.getSnapshot());
			if (signal.aborted) loop.abort(signal.reason);
			return delta;
		};
		let queue = Promise.resolve();
		const serialized = (run) => (args) => {
			const result = queue.then(() => run(args));
			queue = result.catch(() => {});
			return result;
		};
		const tools = { ...input.tools };
		for (const descriptor of events) tools[descriptor.toolName] = {
			description: `Send '${descriptor.type}'. Answers with what it changed.`,
			...descriptor.inputSchema ? { inputSchema: descriptor.inputSchema } : {},
			execute: serialized((args) => callEvent(descriptor.type, descriptor.inputSchema, args))
		};
		const call = runTextRequest(runCtx, "generate", {
			name: input.name ?? (id || src),
			input,
			model: input.model,
			system: input.system,
			prompt: input.prompt,
			messages: input.messages,
			tools,
			maxSteps: input.maxSteps ?? 20,
			temperature: input.temperature,
			maxOutputTokens: input.maxOutputTokens,
			topP: input.topP,
			topK: input.topK,
			seed: input.seed,
			stopSequences: input.stopSequences,
			metadata: input.metadata
		}, self, loop.signal);
		if (runCtx.settleBeforeFinish) {
			const settled = call.then(() => {}, () => {});
			const hold = () => runCtx.settleBeforeFinish(settled);
			if (loop.signal.aborted) hold();
			else loop.signal.addEventListener("abort", hold, { once: true });
		}
		try {
			const { result } = await call;
			return result;
		} catch (error) {
			if (exited()) return void 0;
			throw error;
		}
	} });
	return Object.assign(logic, { kind: "statelyai.actLogic" });
}
function createCountingDecide(runCtx, self, recordLater) {
	return async (attemptRequest, info) => {
		runCtx.consumeModelCall();
		runCtx.emitTrace?.({
			type: "request.start",
			request: attemptRequest
		}, self);
		try {
			const { id } = selfIdAndSrc(self);
			const invokeCallKey = id !== "" ? runCtx.callKey?.(id, self) : void 0;
			const callKey = invokeCallKey === void 0 ? void 0 : `${invokeCallKey}.${attemptRequest.attempts?.length ?? 0}`;
			await runCtx.awaitJournal?.();
			info?.signal?.throwIfAborted();
			const result = await runCtx.decide(runCtx.runId !== void 0 ? {
				...attemptRequest,
				runId: runCtx.runId
			} : attemptRequest, {
				...info,
				...runCtx.runId !== void 0 ? { runId: runCtx.runId } : {},
				...info?.requestId === void 0 && id !== "" ? { requestId: id } : {},
				...info?.callKey === void 0 && callKey !== void 0 ? { callKey } : {}
			});
			const usage = getCallUsage(result);
			const finishReason = getCallFinishReason(result);
			if (usage) {
				const { src } = selfIdAndSrc(self);
				recordLater(() => runCtx.recordUsage?.(usage, {
					kind: "decision",
					...attemptRequest.id ? { id: attemptRequest.id } : {},
					...src !== "" ? { src } : {},
					model: attemptRequest.model,
					...callKey !== void 0 ? { callKey } : {}
				}, self));
			}
			runCtx.emitTrace?.({
				type: "request.end",
				request: attemptRequest,
				output: result.event,
				raw: result,
				...usage !== void 0 ? { usage } : {},
				...finishReason !== void 0 ? { finishReason } : {}
			}, self);
			return result;
		} catch (error) {
			runCtx.emitTrace?.({
				type: "request.error",
				request: attemptRequest,
				error
			}, self);
			throw error;
		}
	};
}
function bindDecisionLogic(logic, runCtx) {
	const decisionLogic = createAsyncLogic({ run: async ({ input, signal, self: selfArg }) => {
		if (!runCtx.decide) throw new Error("No 'decide' executor provided.");
		const self = selfArg;
		const { id } = selfIdAndSrc(self);
		const declaredEventTypes = logic.allowedEventTypes?.(input);
		await Promise.resolve();
		const actorRef = invokingActorOf(self, runCtx);
		const events = actorRef ? getAcceptedEvents(actorRef.getSnapshot(), {
			schemas: runCtx.schemas,
			eventTypes: declaredEventTypes
		}) : [];
		const agentCan = (event) => {
			if (!actorRef) return true;
			const snapshot = actorRef.getSnapshot();
			return !getHumanEventTypes(snapshot, runCtx.schemas?.events).has(event.type) && snapshot.can(event);
		};
		const lowered = logic.request(input);
		const request = {
			...lowered,
			id,
			name: lowered.name ?? id,
			input,
			events
		};
		const withheld = [];
		const options = acceptedDecisionOptions(request, (event) => {
			let accepted;
			try {
				accepted = agentCan(event);
			} catch {
				accepted = false;
			}
			if (!accepted) withheld.push(event);
			return accepted;
		});
		if (options) {
			request.options = options;
			request.withheld = withheld;
		}
		if (actorRef) {
			const humanEventTypes = getHumanEventTypes(actorRef.getSnapshot(), runCtx.schemas?.events);
			request.events = events.filter((event) => !humanEventTypes.has(event.type) && !isEventPattern(event.type));
		}
		if (actorRef && request.events.length === 0) {
			const allowed = declaredEventTypes?.map((type) => `'${type}'`).join(", ") ?? "any";
			const error = new AgentDecisionExhaustedError([]);
			error.message = `Decision '${request.name}' has no event to offer: the current state accepts no event type matching allowedEvents (${allowed}) that a model may send; no model call was made. A wildcard handler such as \`on: { 'desk.*': ... }\` accepts only the matching event types registered in the machine's event schemas.`;
			runCtx.emitTrace?.({
				type: "request.start",
				request
			}, self);
			runCtx.emitTrace?.({
				type: "request.error",
				request,
				error
			}, self);
			throw error;
		}
		if (options?.length === 0) {
			const error = new AgentDecisionExhaustedError([]);
			error.message = `Decision '${request.name}' has no offered option the current snapshot accepts; no model call was made.`;
			runCtx.emitTrace?.({
				type: "request.start",
				request
			}, self);
			runCtx.emitTrace?.({
				type: "request.error",
				request,
				error
			}, self);
			throw error;
		}
		const usageRecords = [];
		const recordLater = (record) => usageRecords.push(record);
		const decide = createCountingDecide(runCtx, self, recordLater);
		const invokeCallKey = id !== "" ? runCtx.callKey?.(id, self) : void 0;
		let priorAttempts = [];
		let chosen;
		try {
			chosen = await resolveDecision(request, { decide: (attemptRequest, info) => {
				priorAttempts = attemptRequest.attempts;
				return decide(attemptRequest, info);
			} }, {
				...invokeCallKey !== void 0 ? { callKey: invokeCallKey } : {},
				maxRetries: lowered.maxRetries ?? logic.maxRetries,
				signal,
				canTake: agentCan
			});
			runCtx.noteDecision?.(chosen, priorAttempts, invokeCallKey === void 0 ? void 0 : invokeCallKey.slice(invokeCallKey.indexOf(":") + 1));
			actorRef?.send(chosen);
		} finally {
			for (const record of usageRecords) record();
		}
		await Promise.resolve();
		return chosen;
	} });
	return Object.assign(decisionLogic, {
		kind: "statelyai.decisionLogic",
		maxRetries: logic.maxRetries,
		request: logic.request,
		withExecutor: (nextExecute) => bindDecisionLogic(logic.withExecutor(nextExecute), runCtx)
	});
}
function getConfiguredInvokeSrcs(machine) {
	const invokes = [];
	collectConfiguredInvokeSrcs(machine.config, machine.config.id ?? "(root)", invokes);
	const srcs = /* @__PURE__ */ new Set();
	for (const { src } of invokes) if (typeof src === "string") srcs.add(src);
	return srcs;
}
const rootTraceRegistry = /* @__PURE__ */ new WeakMap();
let nextProvideRunId = 1;
function rootActorOf(self) {
	let ref = self;
	while (ref?._parent) ref = ref._parent;
	return ref;
}
function rootTraceState(root) {
	let state = rootTraceRegistry.get(root);
	if (!state) {
		const logic = root.logic;
		const machineId = (logic?.config)?.id ?? logic?.id ?? "";
		const machineVersion = logic ? resolveMachineVersion(logic) : "";
		state = {
			runId: `run_${nextProvideRunId++}`,
			seq: 0,
			machineId,
			machineVersion
		};
		rootTraceRegistry.set(root, state);
	}
	return state;
}
function stampRootTrace(root, payload) {
	const state = rootTraceState(root);
	return {
		schemaVersion: 1,
		runId: state.runId,
		seq: ++state.seq,
		timestamp: (/* @__PURE__ */ new Date()).toISOString(),
		machineId: state.machineId,
		machineVersion: state.machineVersion,
		...payload
	};
}
function provideTraceSink(onTrace) {
	if (!onTrace) return;
	return (payload, self) => {
		const root = rootActorOf(self);
		if (root) onTrace(stampRootTrace(root, payload));
	};
}
function provideBindContext(machine, executors, options) {
	const traceSink = provideTraceSink(options.onTrace);
	const onChunk = options.onChunk;
	return {
		generateText: executors.generateText,
		streamText: executors.streamText,
		decide: executors.decide,
		emitTrace: traceSink || onChunk ? createTraceDispatch({
			onTrace: traceSink,
			onChunk: onChunk ? (chunk) => onChunk(chunk) : void 0
		}) : void 0,
		consumeModelCall: () => {},
		recordUsage: (usage, source, self) => {
			deliverUsageEvent({
				type: AGENT_USAGE_EVENT_TYPE,
				...source,
				usage
			}, () => self?._parent);
		},
		actorHolder: { actorRef: void 0 },
		schemas: getRegisteredAgentExecutionOptions(machine).schemas
	};
}
function deliverUsageEvent(event, resolveActorRef, onDropped) {
	const actorRef = resolveActorRef();
	if (!actorRef) return;
	const snapshot = actorRef.getSnapshot();
	if (snapshot?.status !== "active" || !declaresUsageTransition(snapshot)) return;
	if (onDropped?.(event)) return;
	if (!snapshot.can(event)) return;
	actorRef.send(event);
}
function bindTextForProvide(machine, logic, executors, options) {
	return bindTextLogic(logic, provideBindContext(machine, executors, options));
}
function bindDecisionForProvide(machine, logic, executors, options) {
	return bindDecisionLogic(logic, provideBindContext(machine, executors, options));
}
function bindActForProvide(machine, executors, options) {
	return bindActLogic(provideBindContext(machine, executors, options));
}
function bindChildMachineForProvide(childMachine, executors, options, visited) {
	const ctxFor = (target) => provideBindContext(target, executors, options);
	return rebindChildMachine(childMachine, ctxFor(childMachine), visited, ctxFor);
}
function rebindChildMachine(childMachine, runCtx, visited, ctxFor) {
	if (visited.has(childMachine)) return childMachine;
	const childVisited = /* @__PURE__ */ new Set([...visited, childMachine]);
	runCtx = ctxFor ? ctxFor(childMachine) : runCtx;
	const sources = childMachine.sources.actors;
	const wrapped = {};
	for (const [key, logic] of Object.entries(sources)) {
		if (isActLogic(logic)) {
			wrapped[key] = bindActLogic(runCtx);
			continue;
		}
		if (isDecisionLogic(logic)) {
			if (!executorBoundLogics.has(logic)) wrapped[key] = bindDecisionLogic(logic, runCtx);
			continue;
		}
		if (isTextLogic(logic)) {
			if (!executorBoundLogics.has(logic)) wrapped[key] = bindTextLogic(logic, runCtx);
			continue;
		}
		if (isStateMachineLogic(logic)) {
			const rebound = rebindChildMachine(logic, runCtx, childVisited, ctxFor);
			if (rebound !== logic) wrapped[key] = rebound;
			continue;
		}
		if (runCtx.pendingJournal && typeof logic?.transition === "function") wrapped[key] = journalGatedLogic(logic, runCtx.pendingJournal);
	}
	const rebound = Object.keys(wrapped).length > 0 ? childMachine.provide({ actors: wrapped }) : childMachine;
	return runCtx.onChildEvent ? journaledMachine(rebound, runCtx.onChildEvent) : rebound;
}
function journaledMachine(machine, onEvent) {
	return Object.create(machine, { transition: { value: (...args) => {
		onEvent(args[2].self, args[1]);
		return machine.transition(...args);
	} } });
}
function journalGatedLogic(logic, pending) {
	const gate = (result, self) => {
		const [snapshot, effects] = result;
		if (!Array.isArray(effects) || !effects.some((e) => e?.type === "@xstate.effect")) return result;
		const finishing = snapshot?.status === "done";
		return [snapshot, effects.map((effect) => {
			if (effect?.type !== "@xstate.effect") return effect;
			const exec = effect.exec;
			const gated = (...args) => {
				const waiting = pending();
				if (waiting === void 0) return exec(...args);
				waiting.then((ok) => {
					if (ok && (finishing || self.getSnapshot().status === "active")) exec(...args);
				});
			};
			return {
				...effect,
				exec: gated,
				action: gated
			};
		})];
	};
	const overrides = { transition: { value: (...args) => gate(logic.transition(...args), args[2].self) } };
	if (typeof logic.initialTransition === "function") overrides["initialTransition"] = { value: (...args) => gate(logic.initialTransition(...args), args[1].self) };
	return Object.create(logic, overrides);
}
const timerId = (timer) => JSON.stringify(timer);
const logicalTimerId = ({ occurrence: _occurrence, ...timer }) => JSON.stringify(timer);
function toTimerInput(event) {
	const id = event.id;
	if (event.type !== "xstate.timer" || typeof id !== "string" || !id.startsWith("{")) return event;
	return {
		type: "xstate.timer",
		...JSON.parse(id)
	};
}
async function runToQuiescence(runtime, init = {}) {
	let [state, effects] = await runtime.start(init);
	await runtime.execute(effects);
	if (init.event !== void 0 && state.status === "active") {
		[state, effects] = runtime.transition(state, init.event, init.attempts !== void 0 ? { attempts: init.attempts } : void 0);
		await runtime.execute(effects);
	}
	for (let event; event = await runtime.nextEvent();) {
		[state, effects] = runtime.transition(state, event);
		await runtime.execute(effects);
	}
	return runtime.finish();
}
const inboxStates = /* @__PURE__ */ new WeakMap();
function createAgentInbox() {
	const state = {
		queue: [],
		passSent: /* @__PURE__ */ new Set(),
		claimed: false,
		closed: false
	};
	const inbox = { send(event) {
		if (state.closed) return false;
		if (state.runtime) {
			state.passSent.add(event);
			const accepted = state.runtime.send(event);
			if (!accepted) state.closed = true;
			return accepted;
		}
		const waiter = state.waiter;
		if (waiter) {
			state.waiter = void 0;
			waiter(event);
		} else state.queue.push(event);
		return true;
	} };
	inboxStates.set(inbox, state);
	return inbox;
}
function bindInbox(runtime, inbox, openingFromInbox) {
	if (!inbox) return runtime;
	inbox.passSent = new Set(openingFromInbox === void 0 ? [] : [openingFromInbox]);
	for (const event of inbox.queue.splice(0)) {
		inbox.passSent.add(event);
		runtime.send(event);
	}
	inbox.runtime = runtime;
	let status;
	return {
		start: async (init) => {
			const [state, effects] = await runtime.start(init);
			status = state.status;
			return [state, effects];
		},
		transition: (state, event, options) => {
			const [next, effects] = runtime.transition(state, event, options);
			status = next.status;
			return [next, effects];
		},
		execute: (effects) => runtime.execute(effects),
		nextEvent: async () => {
			const event = await runtime.nextEvent();
			if (event === void 0) {
				inbox.runtime = void 0;
				if (status !== "active") inbox.closed = true;
			}
			return event;
		},
		send: (event) => runtime.send(event),
		finish: () => runtime.finish()
	};
}
const ABORTED = Symbol("aborted");
async function nextIdleEvent(snapshot, onIdle, inbox, signal) {
	if (signal?.aborted) return ABORTED;
	const queued = inbox?.queue.shift();
	if (queued !== void 0) return {
		event: queued,
		fromInbox: true
	};
	if (!onIdle) return void 0;
	let onAbort;
	const aborted = new Promise((resolve) => {
		onAbort = () => resolve(ABORTED);
		signal?.addEventListener("abort", onAbort, { once: true });
	});
	try {
		return await waitForIdleAnswer(snapshot, onIdle, inbox, signal, aborted);
	} finally {
		signal?.removeEventListener("abort", onAbort);
	}
}
async function waitForIdleAnswer(snapshot, onIdle, inbox, signal, aborted) {
	const answer = () => onIdle(snapshot, { signal });
	if (!inbox) return Promise.race([aborted, answer().then((event) => ({
		event,
		fromInbox: false
	}))]);
	let waiter;
	const sent = new Promise((resolve) => {
		waiter = (event) => resolve({
			event,
			fromInbox: true
		});
		inbox.waiter = waiter;
	});
	const release = () => {
		if (inbox.waiter === waiter) inbox.waiter = void 0;
	};
	try {
		return await Promise.race([
			aborted,
			sent,
			answer().then((event) => {
				release();
				return {
					event,
					fromInbox: false
				};
			}, (error) => {
				release();
				throw error;
			})
		]);
	} finally {
		release();
	}
}
async function runAgent(machine, options = {}) {
	const { onIdle: idle, inbox, ...rest } = options;
	if (idle === "inbox" && inbox === void 0) throw new AgentError("inbox-required", "runAgent: `onIdle: \"inbox\"` needs an `inbox`.");
	const onIdle = idle === "inbox" ? () => new Promise(() => {}) : idle;
	const inboxState = inbox === void 0 ? void 0 : inboxStates.get(inbox);
	if (inbox !== void 0) {
		if (inboxState === void 0 || inboxState.claimed) throw new AgentError("inbox-in-use", "runAgent: `inbox` must come from createAgentInbox() and serves one runAgent call.");
		inboxState.claimed = true;
	}
	try {
		return await runAgentPasses(machine, rest, onIdle, inboxState);
	} finally {
		if (inboxState) {
			inboxState.closed = true;
			inboxState.runtime = void 0;
			inboxState.queue.length = 0;
		}
	}
}
async function runAgentPasses(machine, rest, onIdle, inbox) {
	if (!onIdle && !inbox) return runToQuiescence(bindInbox(createAgentRuntime(machine, rest), inbox), rest);
	if (rest.inspect !== void 0 && !isStableInspection(rest.inspect)) {
		const userInspect = rest.inspect;
		rest = {
			...rest,
			inspect: stableInspection((event) => {
				if (typeof userInspect === "function") userInspect(event);
				else userInspect.next?.(event);
			})
		};
	}
	const endPass = (persisted) => {
		if (isStableInspection(rest.inspect)) rest.inspect.endPass(persisted);
	};
	let result = await runToQuiescence(bindInbox(createAgentRuntime(machine, rest), inbox), rest);
	endPass(result.persist());
	let modelCallsSpent = (rest.modelCallsSpent ?? 0) + result.usage.modelCalls;
	const { input: _input, events: _events, attempts: _attempts, ...resumeOptions } = rest;
	let answer = rest.event;
	while (result.status === "idle" && (result.ignored === void 0 || result.ignored !== answer && inbox?.passSent.has(result.ignored) === true)) {
		const next = await nextIdleEvent(result.snapshot, onIdle, inbox, rest.signal);
		if (next === void 0) break;
		if (next === ABORTED) {
			result = await runToQuiescence(createAgentRuntime(machine, {
				...resumeOptions,
				modelCallsSpent
			}), {
				...resumeOptions,
				...rest.store === void 0 ? { events: result.events } : {},
				snapshot: result.persist()
			});
			break;
		}
		const { event, fromInbox } = next;
		answer = fromInbox ? void 0 : event;
		result = await runToQuiescence(bindInbox(createAgentRuntime(machine, {
			...resumeOptions,
			modelCallsSpent
		}), inbox, fromInbox ? event : void 0), {
			...resumeOptions,
			...rest.store === void 0 ? { events: result.events } : {},
			snapshot: result.persist(),
			event
		});
		modelCallsSpent += result.usage.modelCalls;
		endPass(result.persist());
	}
	return result;
}
function assertThreadMatchesEvents(threadId, stored, events) {
	for (let index = 0; index < stored.length; index++) {
		const storedEntry = stored[index];
		const givenEntry = events[index];
		const storedHash = storedEntry.verification?.stateHash;
		const givenHash = givenEntry.verification?.stateHash;
		if (!(storedEntry.id === givenEntry.id && storedEntry.index === givenEntry.index && canonicalEventJson(storedEntry.event) === canonicalEventJson(givenEntry.event) && storedEntry.decidedBy === givenEntry.decidedBy && storedEntry.actorPath?.join("\0") === givenEntry.actorPath?.join("\0") && (storedHash === void 0 || givenHash === void 0 || storedHash === givenHash) && (index > 0 || getLogExecutionId([storedEntry]) === getLogExecutionId([givenEntry])))) throw new AgentError("event-log-conflict", `createAgentRuntime: the given \`events\` diverge from thread "${threadId}" at index ${index} (stored entry '${storedEntry.id}', given '${givenEntry.id}') — the log passed in is not this thread's log.`);
	}
}
const QUIESCENT = Symbol("quiescent");
function createAgentRuntime(machine, options = {}) {
	const maxModelCalls = options.maxModelCalls ?? 100;
	const modelCallsSpent = options.modelCallsSpent ?? 0;
	let modelCallCount = 0;
	let budgetExceeded = false;
	let warnedNonSerializable = false;
	const runId = `run_${nextRunAgentTraceId++}`;
	let traceSeq = 0;
	const machineId = machine.config.id ?? machine.id;
	const machineVersion = resolveMachineVersion(machine);
	if (options.metadata !== void 0) assertJsonSerializable(options.metadata, "metadata");
	const initMetadata = options.metadata === void 0 ? void 0 : structuredClone(options.metadata);
	const onTrace = createTraceDispatch({
		onTrace: (payload) => {
			options.onTrace?.({
				schemaVersion: 1,
				runId,
				seq: ++traceSeq,
				timestamp: (/* @__PURE__ */ new Date()).toISOString(),
				machineId,
				machineVersion,
				...payload
			});
		},
		onChunk: options.onChunk,
		onResult: options.onResult,
		onTransition: options.onTransition
	});
	const consumeModelCall = () => {
		if (budgetExceeded) throw new AgentMaxModelCallsExceededError(maxModelCalls);
		if (modelCallsSpent + modelCallCount + 1 > maxModelCalls) {
			budgetExceeded = true;
			throw new AgentMaxModelCallsExceededError(maxModelCalls);
		}
		modelCallCount += 1;
	};
	const countModelCalls = (extra) => {
		modelCallCount += extra;
	};
	const logEntries = [];
	const store = options.store;
	const threadId = options.threadId;
	if (store !== void 0 && (threadId === void 0 || threadId === "")) throw new AgentError("missing-thread-id", "createAgentRuntime: `threadId` is required when `store` is given — it names the log thread to read and append to.");
	let journalChain = Promise.resolve();
	let journalPending = 0;
	let journalError;
	let unflushed = [];
	let flushWaiters = [];
	let resultOwed = false;
	const flushJournal = () => {
		const waiters = flushWaiters;
		flushWaiters = [];
		for (const resolve of waiters) resolve();
		if (store === void 0 || unflushed.length === 0) return;
		const entries = unflushed;
		unflushed = [];
		journalPending++;
		journalChain = journalChain.then(async () => {
			if (journalError !== void 0) return;
			await store.append({
				threadId,
				expectedIndex: entries[0].index,
				entries
			});
		}).catch((error) => {
			journalError ??= error;
			stopRun({
				cause: "journal",
				error
			});
		}).finally(() => {
			journalPending--;
		});
	};
	const journalEntry = (entry) => {
		if (store === void 0) return;
		unflushed.push(entry);
		if (finished) flushJournal();
	};
	const stepSettled = () => {
		if (wake !== void 0 || finished || stopReason !== void 0) {
			flushJournal();
			return Promise.resolve();
		}
		return new Promise((resolve) => {
			flushWaiters.push(resolve);
			setTimeout(flushJournal, 0);
		});
	};
	const drainJournal = async () => {
		if (store === void 0) return;
		flushJournal();
		let tail = journalChain;
		for (;;) {
			await tail;
			if (journalPending === 0 && journalChain === tail) return;
			tail = journalChain;
		}
	};
	const awaitJournal = async () => {
		if (store === void 0) return;
		await stepSettled();
		while (journalPending > 0) await journalChain;
		if (journalError !== void 0) throw journalError;
	};
	let resumedLogLength = 0;
	let logExecutionId;
	const verificationEnabled = options.verification !== false;
	let current;
	let logMachine = machine;
	let loggingEnabled = true;
	const attemptsByEvent = /* @__PURE__ */ new WeakMap();
	const decidedByEvent = /* @__PURE__ */ new WeakMap();
	const openDecisions = /* @__PURE__ */ new Map();
	let logFold;
	const stopLogging = (error) => {
		if (!loggingEnabled) return;
		loggingEnabled = false;
		if (store !== void 0) {
			journalError ??= error;
			stopRun({
				cause: "journal",
				error
			});
			return;
		}
		console.warn(`@statelyai/agent: this run's log stopped at entry ${logEntries.length}, so result.events is incomplete: ${error instanceof Error ? error.message : String(error)}. Pass input and events that JSON can hold.`);
	};
	const takeDecidedBy = (event, actorPath = []) => {
		const chosen = decidedByEvent.get(event);
		if (chosen !== void 0) return chosen;
		const { actorId } = event;
		if ((event.type === "xstate.done.actor" || event.type === "xstate.error.actor") && typeof actorId === "string") {
			const site = agentCallSite(actorPath, actorId);
			const settled = openDecisions.get(site);
			openDecisions.delete(site);
			return settled;
		}
	};
	const appendLogEntry = (event, attempts, decidedBy, actorPath) => {
		if (!loggingEnabled) return;
		let entry;
		try {
			entry = createReplayEntry(logMachine, logEntries, event, {
				machineVersion,
				verification: false,
				...attempts !== void 0 ? { attempts } : {},
				...decidedBy !== void 0 ? { decidedBy } : {},
				...actorPath !== void 0 ? { actorPath } : {}
			});
		} catch (error) {
			stopLogging(error);
			return;
		}
		if (logFold !== null) try {
			logFold ??= foldLog(logMachine, logEntries, {
				machineVersion,
				verify: false
			});
			const folded = logFold.apply(entry);
			if (verificationEnabled) entry.verification = { stateHash: getSnapshotStateHash(folded) };
		} catch {
			logFold = null;
		}
		logEntries.push(entry);
		journalEntry(entry);
		observe("onEvent", () => options.onEvent?.(entry));
		return entry;
	};
	const recordUsage = (usage, source = {}, self) => {
		const event = {
			type: AGENT_USAGE_EVENT_TYPE,
			...source,
			usage,
			budget: {
				modelCalls: modelCallsSpent + modelCallCount,
				maxModelCalls
			}
		};
		if (source.kind === "text") resultOwed = true;
		let delivered = false;
		deliverUsageEvent(event, () => rootFacade(() => delivered = true, source.kind === "decision" ? void 0 : self), (dropped) => {
			if (!finished) return false;
			onTrace({
				type: "usage.dropped",
				event: dropped,
				reason: "settled"
			});
			return true;
		});
		if (!delivered) appendLogEntry(event);
	};
	const runUsage = () => ({
		...getUsageFromEvents(logEntries.slice(resumedLogLength)),
		modelCalls: modelCallCount
	});
	const warnNonSerializableContext = (snapshot) => {
		if (warnedNonSerializable || process.env.NODE_ENV === "production") return;
		let offending = [];
		try {
			offending = findNonSerializableContextPaths(snapshot.context);
		} catch {
			return;
		}
		if (offending.length === 0) return;
		warnedNonSerializable = true;
		console.warn(`createAgentRuntime: context holds value(s) that will not survive snapshot persist/resume (JSON round-trip): ${offending.join(", ")}. Persist only JSON-serializable context, or convert these before the run settles.`);
	};
	const provided = machine.provide({
		actors: options.actors,
		...options.actions && { actions: options.actions }
	});
	logMachine = provided;
	const effectiveSources = provided.sources.actors;
	const executors = { ...options.executors };
	assertBindable(provided, effectiveSources, executors);
	const rootFacade = (onSend, from) => ({
		getSnapshot: () => current,
		send: (event) => {
			onSend?.();
			const sender = from;
			let root = sender;
			while (root?._parent) root = root._parent;
			if (sender?.system?.sendEvent && root !== void 0 && root !== sender) sender.system.sendEvent(sender, root, event);
			else enqueue(event);
		}
	});
	const actorHolder = { actorRef: rootFacade() };
	const deliveryWaiters = /* @__PURE__ */ new Map();
	let committedWaiters = [];
	const releaseCommitted = () => {
		const released = committedWaiters;
		committedWaiters = [];
		for (const release of released) release();
	};
	const releaseAllDeliveries = () => {
		committedWaiters.push(...deliveryWaiters.values());
		deliveryWaiters.clear();
		releaseCommitted();
	};
	const settling = /* @__PURE__ */ new Set();
	let markStopped;
	const stopped = new Promise((resolve) => {
		markStopped = resolve;
	});
	const runCtx = {
		generateText: executors.generateText,
		streamText: executors.streamText,
		decide: executors.decide,
		emitTrace: onTrace,
		consumeModelCall,
		countModelCalls,
		recordUsage,
		actorHolder,
		awaitJournal,
		awaitDelivery: (event) => new Promise((resolve) => {
			if (finished || stopReason !== void 0) resolve();
			else deliveryWaiters.set(event, resolve);
		}),
		settleBeforeFinish: (settled) => {
			settling.add(settled);
			settled.then(() => settling.delete(settled));
		},
		runId,
		schemas: getRegisteredAgentExecutionOptions(machine).schemas,
		pendingJournal: () => store !== void 0 && (journalPending > 0 || unflushed.length > 0) ? awaitJournal().then(() => stopReason === void 0, () => false) : void 0,
		onChildEvent: (self, event) => {
			if (finished || event.type === "xstate.stop") return;
			const actorPath = actorPathOf(self);
			if (actorPath.length === 0) return;
			appendLogEntry(event, attemptsByEvent.get(event), takeDecidedBy(event, actorPath), actorPath);
		},
		noteDecision: (event, attempts, decidedBy) => {
			if (decidedBy !== void 0) {
				decidedByEvent.set(event, decidedBy);
				openDecisions.set(decidedBy.slice(0, decidedBy.lastIndexOf("#")), decidedBy);
			}
			if (attempts.length === 0) return;
			try {
				assertJsonSerializable(attempts, "attempts");
			} catch {
				return;
			}
			attemptsByEvent.set(event, attempts);
		}
	};
	const wrappedSources = {};
	for (const [key, logic] of Object.entries(effectiveSources)) {
		if (isActLogic(logic)) {
			wrappedSources[key] = bindActLogic(runCtx);
			continue;
		}
		if (isDecisionLogic(logic)) {
			wrappedSources[key] = bindDecisionLogic(logic, runCtx);
			continue;
		}
		if (isTextLogic(logic)) {
			if (!executorBoundLogics.has(logic)) wrappedSources[key] = bindTextLogic(logic, runCtx);
			continue;
		}
		if (isStateMachineLogic(logic)) {
			const rebound = rebindChildMachine(logic, runCtx, /* @__PURE__ */ new Set([machine]));
			if (rebound !== logic) wrappedSources[key] = rebound;
			continue;
		}
		if (runCtx.pendingJournal && typeof logic?.transition === "function") wrappedSources[key] = journalGatedLogic(logic, runCtx.pendingJournal);
	}
	const boundMachine = provided.provide({ actors: wrappedSources });
	const mailbox = [];
	const hostQueue = [];
	let wake;
	const fromMailbox = /* @__PURE__ */ new WeakSet();
	let stopReason;
	let started = false;
	let finished = false;
	let ignoredEvent;
	const enqueue = (event, fromHost = false) => {
		if (finished) return;
		if (!fromHost) fromMailbox.add(event);
		const waiting = wake;
		if (waiting) {
			wake = void 0;
			waiting(event);
		} else if (fromHost) hostQueue.push(event);
		else mailbox.push(event);
	};
	const inProcessTimers = options.timers === void 0 || options.timers === "in-process";
	const timerHandles = /* @__PURE__ */ new Map();
	const hostTimerIds = /* @__PURE__ */ new Map();
	const timerKey = (source, id) => `${source?.address ?? "(root)"}::${id}`;
	const armTimer = (source, isRoot, timer, delay) => {
		const id = timerId(timer);
		if (isRoot && !inProcessTimers) {
			const host = options.timers;
			const replaced = hostTimerIds.get(logicalTimerId(timer));
			if (replaced !== void 0 && replaced !== id) host.cancel(replaced);
			hostTimerIds.set(logicalTimerId(timer), id);
			host.schedule({
				id,
				delay
			});
			return;
		}
		const key = timerKey(isRoot ? void 0 : source, logicalTimerId(timer));
		clearTimeout(timerHandles.get(key));
		timerHandles.set(key, setTimeout(() => {
			timerHandles.delete(key);
			const timerEvent = {
				type: "xstate.timer",
				...timer
			};
			if (isRoot) enqueue(timerEvent);
			else if (source) deliverEvent(source, source, timerEvent);
			recheck();
		}, delay));
	};
	const childrenBusy = (snapshot, nested = false) => Object.values(snapshot?.children ?? {}).some((child) => {
		const childSnapshot = child?.getSnapshot?.();
		if (childSnapshot?.status !== "active") return nested && (childSnapshot?.status === "done" || childSnapshot?.status === "error");
		return isMachineSnapshot(childSnapshot) ? childrenBusy(childSnapshot, true) : true;
	});
	const workInFlight = () => childrenBusy(current) || timerHandles.size > 0;
	let recheckScheduled = false;
	const recheck = () => {
		if (wake === void 0 || recheckScheduled) return;
		if (stopReason === void 0 && workInFlight()) return;
		recheckScheduled = true;
		setTimeout(() => {
			recheckScheduled = false;
			if (wake !== void 0 && (stopReason !== void 0 || !workInFlight())) {
				const waiting = wake;
				wake = void 0;
				waiting(QUIESCENT);
			}
		}, 0);
	};
	const stopChildren = (snapshot) => {
		for (const child of Object.values(snapshot?.children ?? {})) try {
			if (child) stopActor(child);
		} catch {}
		for (const handle of timerHandles.values()) clearTimeout(handle);
		timerHandles.clear();
	};
	let persistedAtStop;
	const stopRun = (reason) => {
		if (finished || stopReason !== void 0) return;
		stopReason = reason;
		markStopped();
		try {
			persistedAtStop = current && boundMachine.getPersistedSnapshot(current);
		} catch {}
		stopChildren(current);
		releaseAllDeliveries();
		recheck();
	};
	const abortNow = () => stopRun({
		cause: "aborted",
		error: options.signal?.reason ?? /* @__PURE__ */ new Error("Aborted")
	});
	let pendingAbort;
	let abortApplied = false;
	const sentEvents = /* @__PURE__ */ new WeakSet();
	let abortTimer;
	const onAbort = () => {
		const abortWith = options.abortWith;
		if (abortWith === void 0) {
			abortNow();
			return;
		}
		let event;
		try {
			event = typeof abortWith.event === "function" ? abortWith.event(options.signal?.reason) : abortWith.event;
		} catch (error) {
			stopRun({
				cause: "aborted",
				error
			});
			return;
		}
		if (runtime.send(event) === false) {
			abortNow();
			return;
		}
		pendingAbort = event;
		if (abortWith.timeout !== void 0) abortTimer = setTimeout(() => {
			if (current?.status === "active") abortNow();
		}, abortWith.timeout);
	};
	const emitFromRoot = (event) => {
		onTrace({
			type: "emit",
			event
		});
		const on = options.on ?? {};
		observe(`on['${event.type}']`, () => on[event.type]?.(event));
		if (event.type !== "*") observe("on['*']", () => on["*"]?.(event));
	};
	const inspect = options.inspect === void 0 ? void 0 : isStableInspection(options.inspect) ? options.inspect : stableInspection((event) => {
		if (typeof options.inspect === "function") options.inspect(event);
		else options.inspect?.next?.(event);
	});
	const completionOf = (child) => {
		const snapshot = child.getSnapshot();
		if (snapshot.status === "done") return {
			type: "xstate.done.actor",
			output: snapshot.output,
			actorId: child.id,
			sessionId: child.sessionId
		};
		if (snapshot.status === "error") return {
			type: "xstate.error.actor",
			error: snapshot.error,
			actorId: child.id,
			sessionId: child.sessionId
		};
	};
	const restoredRootCompletions = (snapshot) => Object.values(snapshot.children ?? {}).map((child) => child ? completionOf(child) : void 0).filter((event) => event !== void 0);
	const reportRestoredCompletions = (actor) => {
		const snapshot = actor.getSnapshot();
		if (snapshot.status !== "active") return;
		for (const child of Object.values(snapshot.children ?? {})) {
			if (!child) continue;
			const childSnapshot = child.getSnapshot();
			if ((childSnapshot.status === "done" || childSnapshot.status === "error") && child._restored) terminateActor(child, childSnapshot.status === "done" ? {
				status: "done",
				output: childSnapshot.output,
				error: void 0
			} : {
				status: "error",
				output: void 0,
				error: childSnapshot.error
			});
			else reportRestoredCompletions(child);
		}
	};
	let execution;
	execution = createDurable(boundMachine, {
		startActor: (actor) => {
			actor.subscribe({
				next: recheck,
				complete: recheck,
				error: recheck
			});
			actor.start();
			reportRestoredCompletions(actor);
		},
		enqueueRootEvent: (_source, event) => enqueue(event),
		executeAction: (action, _metadata, runtime) => action.exec(runtime),
		waitForEvent: () => {
			const queued = hostQueue.shift() ?? mailbox.shift();
			if (queued !== void 0) return queued;
			if (resultOwed) {
				resultOwed = false;
				setTimeout(flushJournal, 0);
			} else flushJournal();
			if (stopReason !== void 0 || finished || !workInFlight()) return QUIESCENT;
			return new Promise((resolve) => {
				wake = resolve;
			});
		},
		emitEvent: (source, event) => {
			if (source.address === execution.rootAddress) emitFromRoot(event);
			else source._emit?.(event);
		},
		scheduleTimer: (source, timer, delay) => {
			armTimer(source, source.address === execution.rootAddress, timer, delay);
		},
		cancelTimer: (source, timer) => {
			const logicalId = logicalTimerId(timer);
			const isRoot = source.address === execution.rootAddress;
			if (isRoot && !inProcessTimers) {
				const id = hostTimerIds.get(logicalId) ?? timerId(timer);
				hostTimerIds.delete(logicalId);
				options.timers.cancel(id);
				return;
			}
			const key = timerKey(isRoot ? void 0 : source, logicalId);
			clearTimeout(timerHandles.get(key));
			timerHandles.delete(key);
		},
		cancelAllTimers: (source) => {
			const isRoot = source.address === execution.rootAddress;
			const prefix = timerKey(isRoot ? void 0 : source, "");
			for (const [key, handle] of timerHandles) if (key.startsWith(prefix)) {
				clearTimeout(handle);
				timerHandles.delete(key);
			}
		}
	}, inspect ? { inspect } : void 0);
	const runErrorCause = (error) => budgetExceeded ? "max-model-calls" : wrapsDecisionExhausted(error) ? "decision-exhausted" : "machine";
	const commit = (snapshot, event, ignored = false) => {
		const from = { value: (current ?? snapshot).value };
		current = snapshot;
		onTrace({
			type: "machine.transition",
			from,
			snapshot,
			event,
			...ignored ? { ignored: true } : {}
		});
	};
	const isStaleChildEvent = (event) => {
		if (!event.type.startsWith("xstate.done.actor") && !event.type.startsWith("xstate.error.actor")) return false;
		const { sessionId, actorId } = event;
		return !Object.values(current?.children ?? {}).some((child) => sessionId !== void 0 ? child?.sessionId === sessionId : child?.id === actorId);
	};
	const runtime = {
		async start(init = {}) {
			if (started) throw new AgentError("runtime-started", "createAgentRuntime: `start` was already called.");
			started = true;
			let resumeEvents = init.events;
			let resumedFromStore = false;
			if (store !== void 0) {
				const storedThread = await store.read(threadId);
				if (resumeEvents !== void 0) {
					if (storedThread.length !== resumeEvents.length) throw new AgentEventLogConflictError(threadId, resumeEvents.length, storedThread.length);
					assertThreadMatchesEvents(threadId, storedThread, resumeEvents);
					resumedFromStore = storedThread.length > 0;
				} else if (storedThread.length > 0) {
					resumeEvents = storedThread;
					resumedFromStore = true;
				}
			}
			const resolvedInput = resolveMachineInput(machine, init.input, "createAgentRuntime");
			const threadInit = resumeEvents?.[0]?.event;
			if (resumedFromStore && init.input !== void 0 && threadInit !== void 0 && Object.hasOwn(threadInit, "input")) {
				if (canonicalJson(threadInit.input) !== canonicalJson(resolvedInput)) throw new AgentError("thread-input-mismatch", `createAgentRuntime: thread '${threadId}' was started with different input. A thread that already has entries is resumed, not restarted; give a new run a new threadId.`);
			}
			let effectiveSnapshot = init.snapshot;
			let seedInitEntry;
			const restoredPersistedSnapshot = () => {
				try {
					const restored = restoreMachineSnapshot(logMachine, init.snapshot);
					return logMachine.getPersistedSnapshot(restored);
				} catch {
					return;
				}
			};
			const appendInitEntry = (candidates, metadata) => {
				let lastError;
				for (const candidate of candidates) for (const verification of verificationEnabled ? [true, false] : [false]) {
					let entry;
					try {
						entry = initEntry(logMachine, candidate, {
							machineVersion,
							verification,
							metadata
						});
					} catch (error) {
						lastError = error;
						continue;
					}
					logEntries.push(entry);
					journalEntry(entry);
					observe("onEvent", () => options.onEvent?.(entry));
					return;
				}
				stopLogging(lastError);
			};
			const snapshotInitCandidates = () => {
				const restored = restoredPersistedSnapshot();
				return [...restored !== void 0 ? [{ snapshot: restored }] : [], { snapshot: init.snapshot }];
			};
			if (resumeEvents !== void 0 && resumeEvents.length > 0) {
				validateReplayEntries(resumeEvents);
				const tail = resumeEvents[resumeEvents.length - 1];
				const inheritedExecutionId = getLogExecutionId(resumeEvents);
				if (resumeEvents[0].machineId !== machineId) throw new AgentMachineVersionMismatchError(tail.id, tail.index, {
					machineId,
					machineVersion
				}, {
					machineId: resumeEvents[0].machineId,
					machineVersion: tail.machineVersion
				});
				if (tail.machineVersion === machineVersion) {
					logEntries.push(...resumeEvents);
					resumedLogLength = logEntries.length;
					logExecutionId = inheritedExecutionId;
					const cachedMeta = readAgentMeta(init.snapshot);
					const tailStateHash = tail.verification?.stateHash;
					const tailCache = init.snapshot !== void 0 && inheritedExecutionId !== void 0 && cachedMeta?.logId === inheritedExecutionId && cachedMeta.logIndex === resumeEvents.length && tailStateHash !== void 0 && hashResumeSnapshot(init.snapshot) === tailStateHash;
					if (!(tailCache && cachedMeta?.timerOccurrences === true)) {
						const cachedIndex = cachedMeta?.logIndex;
						if (init.snapshot !== void 0 && typeof cachedIndex === "number" && cachedIndex >= 1 && cachedIndex <= resumeEvents.length && resumeEvents[cachedIndex - 1].verification?.stateHash !== void 0) {
							const atCache = replay(logMachine, resumeEvents.slice(0, cachedIndex), {
								machineVersion,
								verify: false
							});
							const expected = getSnapshotStateHash(atCache.persistedSnapshot);
							const actual = hashResumeSnapshot(init.snapshot);
							if (expected !== actual) throw new AgentSnapshotDivergedError(expected, actual, cachedIndex);
						}
						logFold = foldLog(logMachine, resumeEvents, {
							machineVersion,
							verify: true
						});
						effectiveSnapshot = logFold.persistedSnapshot;
						if (tailCache) carryTimerStarts(init.snapshot, effectiveSnapshot);
					}
				} else {
					if (init.snapshot === void 0) throw new AgentMachineVersionMismatchError(tail.id, tail.index, {
						machineId,
						machineVersion
					}, {
						machineId: tail.machineId,
						machineVersion: tail.machineVersion
					});
					const bridgeMeta = readAgentMeta(init.snapshot);
					const forkedFrom = resumeEvents[0].metadata?.forkedFrom;
					const parentCache = forkedFrom?.executionId !== void 0 && bridgeMeta?.logId === forkedFrom.executionId && forkedFrom.logIndex === resumeEvents.length;
					if (inheritedExecutionId === void 0 || bridgeMeta?.logId !== inheritedExecutionId && !parentCache) throw new AgentMachineVersionMismatchError(tail.id, tail.index, {
						machineId,
						machineVersion
					}, {
						machineId: tail.machineId,
						machineVersion: tail.machineVersion
					});
					const bridgeTailHash = tail.verification?.stateHash;
					const bridgeSnapshotHash = hashResumeSnapshot(init.snapshot);
					if (bridgeMeta.logIndex !== resumeEvents.length) throw new AgentSnapshotDivergedError(bridgeTailHash ?? "(unrecorded)", bridgeSnapshotHash, resumeEvents.length);
					if (bridgeTailHash !== void 0 && bridgeSnapshotHash !== bridgeTailHash) throw new AgentSnapshotDivergedError(bridgeTailHash, bridgeSnapshotHash, resumeEvents.length);
					logExecutionId = inheritedExecutionId;
					const migratedFrom = {
						machineVersion: tail.machineVersion,
						logIndex: resumeEvents.length
					};
					seedInitEntry = () => appendInitEntry(snapshotInitCandidates(), {
						...initMetadata,
						...logExecutionId !== void 0 ? { executionId: logExecutionId } : {},
						migratedFrom
					});
				}
			} else if (init.snapshot !== void 0) {
				logExecutionId = crypto.randomUUID();
				seedInitEntry = () => appendInitEntry(snapshotInitCandidates(), {
					...initMetadata,
					executionId: logExecutionId
				});
			} else {
				logExecutionId = crypto.randomUUID();
				seedInitEntry = () => appendInitEntry([resolvedInput !== void 0 ? { input: resolvedInput } : {}], {
					...initMetadata,
					executionId: logExecutionId
				});
			}
			if (effectiveSnapshot !== void 0) assertRestorableSnapshot(logMachine, effectiveSnapshot);
			const resumedHistory = [...logEntries];
			const siteCallCounts = /* @__PURE__ */ new Map();
			const mintedCallKeys = /* @__PURE__ */ new WeakMap();
			runCtx.callKey = (siteId, self) => {
				if (logExecutionId === void 0) return;
				const memoized = self === void 0 ? void 0 : mintedCallKeys.get(self);
				if (memoized !== void 0) return memoized;
				const actorPath = actorPathOf(self?._parent);
				const site = agentCallSite(actorPath, siteId);
				const startedHere = siteCallCounts.get(site) ?? 0;
				siteCallCounts.set(site, startedHere + 1);
				openDecisions.delete(site);
				if (logFold === void 0 && loggingEnabled && logEntries.length > 0) try {
					logFold = foldLog(logMachine, logEntries, {
						machineVersion,
						verify: false
					});
				} catch {
					logFold = null;
				}
				const n = logFold && loggingEnabled ? logFold.starts(site) : agentCallOccurrence(resumedHistory, siteId, actorPath) + startedHere;
				const key = `${logExecutionId}:${site}#${n}`;
				if (self !== void 0) mintedCallKeys.set(self, key);
				return key;
			};
			seedInitEntry?.();
			const resumeEvent = init.event;
			onTrace({
				type: "run.start",
				...resolvedInput !== void 0 ? { input: resolvedInput } : {},
				...effectiveSnapshot !== void 0 ? { snapshot: effectiveSnapshot } : {},
				...resumeEvent !== void 0 ? { event: resumeEvent } : {}
			});
			if (options.signal) {
				if (options.signal.aborted && options.abortWith !== void 0) onAbort();
				else if (options.signal.aborted) stopReason = {
					cause: "aborted",
					error: options.signal.reason ?? /* @__PURE__ */ new Error("Aborted")
				};
				else options.signal.addEventListener("abort", onAbort);
			}
			let snapshot;
			let effects = [];
			const initEvent = {
				type: "@xstate.init",
				...resolvedInput !== void 0 ? { input: resolvedInput } : {}
			};
			if (effectiveSnapshot === void 0) [snapshot, effects] = execution.initialTransition(resolvedInput);
			else {
				try {
					[snapshot, effects] = execution.restore(effectiveSnapshot);
					for (const event of restoredRootCompletions(snapshot)) enqueue(event);
				} catch (error) {
					try {
						current = execution.initialTransition(resolvedInput)[0];
					} catch {
						current = {
							status: "error",
							error,
							context: void 0
						};
					}
					stopReason ??= {
						cause: "machine",
						error
					};
					return [current, []];
				}
				current = snapshot;
			}
			commit(snapshot, initEvent);
			return [snapshot, effects];
		},
		transition(state, event, transitionOptions) {
			if (finished) throw new AgentError("runtime-finished", "createAgentRuntime: the run has finished; start a new runtime to continue.");
			if (stopReason !== void 0) return [state, []];
			if (pendingAbort !== void 0 && event !== pendingAbort && !fromMailbox.has(event) && !sentEvents.has(event)) return [state, []];
			event = toTimerInput(event);
			const attempts = transitionOptions?.attempts ?? attemptsByEvent.get(event);
			if (transitionOptions?.attempts !== void 0) assertJsonSerializable(transitionOptions.attempts, "attempts");
			const [next, effects] = execution.transition(state, event);
			const ignored = !fromMailbox.has(event) && next === state && effects.length === 0;
			if (event === pendingAbort) {
				pendingAbort = void 0;
				abortApplied = !ignored;
				if (ignored) {
					abortNow();
					return [state, []];
				}
			}
			if (ignored) ignoredEvent = event;
			appendLogEntry(event, attempts, takeDecidedBy(event));
			const waiter = deliveryWaiters.get(event);
			if (waiter) {
				deliveryWaiters.delete(event);
				committedWaiters.push(waiter);
			}
			if (stopReason !== void 0) return [state, []];
			commit(next, event, ignored);
			return [next, effects];
		},
		async execute(effects) {
			if (stopReason !== void 0 || finished || effects.length === 0) {
				releaseCommitted();
				return;
			}
			try {
				await execution.executeEffects(effects);
			} catch (error) {
				stopRun({
					cause: "machine",
					error
				});
			}
			releaseCommitted();
			recheck();
		},
		async nextEvent() {
			for (;;) {
				if (finished || stopReason !== void 0 || current?.status !== "active") return;
				const event = hostQueue.shift() ?? await execution.waitForEvent();
				if (event === QUIESCENT || stopReason !== void 0) return;
				if (isStaleChildEvent(event)) continue;
				return event;
			}
		},
		send(event) {
			if (finished) throw new AgentError("runtime-finished", "createAgentRuntime: the run has finished; start a new runtime to send it events.");
			if (stopReason !== void 0 || current !== void 0 && current.status !== "active") return false;
			sentEvents.add(event);
			enqueue(event, true);
			return true;
		},
		async finish() {
			if (finished) throw new AgentError("runtime-finished", "createAgentRuntime: `finish` was already called.");
			clearTimeout(abortTimer);
			if ((pendingAbort !== void 0 || abortApplied) && current?.status === "active") abortNow();
			while (stopReason === void 0 && settling.size > 0) {
				releaseAllDeliveries();
				await Promise.race([Promise.all(settling), stopped]);
			}
			const journaledUsage = /* @__PURE__ */ new Set();
			for (;;) {
				await drainJournal();
				const usage = mailbox.filter((event) => event.type === "@agent.usage" && !journaledUsage.has(event));
				if (usage.length === 0) break;
				for (const event of usage) {
					journaledUsage.add(event);
					appendLogEntry(event);
				}
			}
			const snapshot = current;
			let outcome;
			if (stopReason !== void 0) outcome = {
				status: "error",
				cause: stopReason.cause === "machine" ? runErrorCause(stopReason.error) : stopReason.cause,
				error: stopReason.error,
				snapshot
			};
			else if (snapshot.status === "done") outcome = {
				status: "done",
				output: snapshot.output,
				snapshot
			};
			else if (snapshot.status === "error") outcome = {
				status: "error",
				cause: runErrorCause(snapshot.error),
				error: snapshot.error,
				snapshot
			};
			else if (snapshot.status === "stopped") outcome = {
				status: "error",
				cause: "stopped",
				error: /* @__PURE__ */ new Error("Actor stopped externally."),
				snapshot
			};
			else {
				warnNonSerializableContext(snapshot);
				outcome = {
					status: "idle",
					snapshot
				};
			}
			let persistedSnapshot = persistedAtStop;
			let persistenceError;
			if (outcome.status !== "done" && persistedSnapshot === void 0) try {
				persistedSnapshot = boundMachine.getPersistedSnapshot(snapshot);
			} catch (error) {
				persistenceError = error;
			}
			const logIndexAtSettle = logEntries.length;
			const persist = () => {
				if (persistenceError !== void 0) throw persistenceError;
				persistedSnapshot ??= boundMachine.getPersistedSnapshot(snapshot);
				persistedSnapshot.agentMeta = {
					machineId,
					version: machineVersion,
					...logExecutionId !== void 0 ? { logId: logExecutionId } : {},
					logIndex: logIndexAtSettle,
					timerOccurrences: true
				};
				return persistedSnapshot;
			};
			finished = true;
			flushJournal();
			releaseAllDeliveries();
			const journalAtSettle = journalChain;
			const result = {
				...outcome,
				events: [...logEntries],
				persist,
				drain: drainJournal,
				usage: runUsage(),
				...ignoredEvent !== void 0 ? { ignored: ignoredEvent } : {}
			};
			onTrace({
				type: "run.end",
				...outcome
			});
			options.signal?.removeEventListener("abort", onAbort);
			stopChildren(snapshot);
			if (wake !== void 0) {
				const waiting = wake;
				wake = void 0;
				waiting(QUIESCENT);
			}
			await journalAtSettle;
			return result;
		}
	};
	return runtime;
}
function traceTransitions(onTrace) {
	const lastValue = /* @__PURE__ */ new WeakMap();
	return (inspectionEvent) => {
		if (inspectionEvent.type !== "@xstate.transition") return;
		const actorRef = inspectionEvent.actorRef;
		if (actorRef?._parent) return;
		const root = actorRef;
		const snapshot = inspectionEvent.snapshot;
		const from = { value: lastValue.get(root) ?? snapshot.value };
		lastValue.set(root, snapshot.value);
		onTrace(stampRootTrace(root, {
			type: "machine.transition",
			from,
			snapshot,
			event: inspectionEvent.event
		}));
	};
}
function isAgentIdle(snapshot) {
	if (snapshot.status !== "active") return false;
	return snapshot.nodes.some((node) => {
		const meta = node.meta;
		return typeof meta === "object" && meta !== null && "interaction" in meta;
	}) || getAcceptedEvents(snapshot).length > 0;
}
// src/internal/effects.ts
function mapEffects(effects, wrap) {
	const source = effects;
	const out = {};
	for (let level = effects; level !== null && level !== Object.prototype; level = Object.getPrototypeOf(level)) for (const name of Object.getOwnPropertyNames(level)) {
		if (name === "constructor" || name in out) continue;
		const value = source[name];
		out[name] = typeof value === "function" ? wrap(name, value.bind(effects)) : value;
	}
	return out;
}
function isAsyncIterable(value) {
	return value !== null && (typeof value === "object" || typeof value === "function") && typeof value[Symbol.asyncIterator] === "function";
}
export { serializeTraceEvent as _, AgentSnapshotInvalidError as a, decideNext as b, bindDecisionForProvide as c, createAgentRuntime as d, getConfiguredInvokeSrcs as f, runToQuiescence as g, runAgent as h, AgentSnapshotDivergedError as i, bindTextForProvide as l, isStateMachineLogic as m, mapEffects as n, bindActForProvide as o, isAgentIdle as p, AgentMaxModelCallsExceededError as r, bindChildMachineForProvide as s, isAsyncIterable as t, createAgentInbox as u, toJsonValue as v, traceTransitions as y };
