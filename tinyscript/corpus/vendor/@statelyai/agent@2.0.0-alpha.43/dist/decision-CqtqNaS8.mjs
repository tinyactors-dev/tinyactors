import { createAsyncLogic, getNextTransitions } from "xstate";
import { E as DECIDE_ACTOR, U as executorBoundLogics, V as resolveTextLogicValue, W as getAgentExecutionOptions, dt as isRecord, ft as AgentError, ot as userMessage, st as validateSchemaSync, u as canonicalEventJson } from "./event-log-DVFZtFQo.mjs";
// src/events.ts
var AgentInvalidEventPayloadError = class extends AgentError {
	eventType;
	constructor(eventType, detail) {
		super("invalid-event-payload", `Invalid event payload for '${eventType}': ${detail}`);
		this.name = "AgentInvalidEventPayloadError";
		this.eventType = eventType;
	}
};
const EVENT_TOOL_PREFIX = "send_event_";
function hashString(value) {
	let hash = 5381;
	for (let i = 0; i < value.length; i++) hash = hash * 33 ^ value.charCodeAt(i);
	return (hash >>> 0).toString(36);
}
function sanitizeEventToolName(eventType) {
	const sanitizedType = eventType.replace(/[^a-zA-Z0-9_-]/g, "_") || "event";
	const base = `${EVENT_TOOL_PREFIX}${sanitizedType}`;
	if (base.length <= 64) return base;
	const hash = hashString(eventType);
	const prefixLength = 64 - hash.length - 1;
	return `${base.slice(0, prefixLength)}_${hash}`;
}
function disambiguateEventToolName(toolName, eventType, usedToolNames) {
	if (!usedToolNames.has(toolName)) {
		usedToolNames.add(toolName);
		return toolName;
	}
	const suffix = `_${hashString(eventType)}`;
	const uniqueToolName = `${toolName.slice(0, 64 - suffix.length)}${suffix}`;
	usedToolNames.add(uniqueToolName);
	return uniqueToolName;
}
function matchesEventPattern(eventType, pattern) {
	if (pattern === "*") return true;
	if (pattern.endsWith(".*")) return eventType.startsWith(`${pattern.slice(0, -1)}`);
	return eventType === pattern;
}
function matchesHandlerDescriptor(eventType, descriptor) {
	if (descriptor === eventType || descriptor === "*") return true;
	if (!descriptor.endsWith(".*")) return false;
	const descriptorTokens = descriptor.split(".");
	const eventTokens = eventType.split(".");
	for (let index = 0; index < descriptorTokens.length; index++) {
		if (descriptorTokens[index] === "*") return index === descriptorTokens.length - 1;
		if (descriptorTokens[index] !== eventTokens[index]) return false;
	}
	return true;
}
const RESERVED_AGENT_EVENT_PREFIX = "@agent.";
function isReservedAgentEvent(eventType) {
	return eventType.startsWith(RESERVED_AGENT_EVENT_PREFIX);
}
function isEventPattern(entry) {
	return entry === "*" || entry.endsWith(".*");
}
function parseAgentEvent(source, payload, options = {}) {
	if (!isRecord(payload) || typeof payload.type !== "string") throw new AgentInvalidEventPayloadError("(unknown)", "expected an object with a string `type`.");
	const event = payload;
	if (isReservedAgentEvent(event.type)) throw new AgentInvalidEventPayloadError(event.type, "this event type is reserved for the library and cannot be sent from outside.");
	const machine = typeof source.provide === "function" ? source : source.machine;
	const registered = getAgentExecutionOptions(machine)?.schemas;
	const inputSchema = (options.events ?? options.schemas?.events ?? registered?.events)?.[event.type];
	if (!inputSchema) return event;
	const { type, ...fields } = event;
	try {
		return {
			...validateSchemaSync(inputSchema, fields),
			type
		};
	} catch (error) {
		throw new AgentInvalidEventPayloadError(event.type, error instanceof Error ? error.message : String(error));
	}
}
function getAcceptedEvents(snapshot, options = {}) {
	const humanEventTypes = options.actor === "agent" ? getHumanEventTypes(snapshot, options.events ?? options.schemas?.events) : /* @__PURE__ */ new Set();
	return describeEventTransitions(snapshot, getNextTransitions(snapshot), humanEventTypes, options);
}
function getActEvents(snapshot, invokeId, options = {}) {
	const transitions = [...getNextTransitions(snapshot)];
	const node = snapshot.nodes.find((stateNode) => stateNode.invoke.some((invoke) => invoke.id === invokeId));
	const collect = (stateNode, descend) => {
		for (const list of stateNode.transitions.values()) transitions.push(...list);
		if (descend) for (const child of Object.values(stateNode.states)) collect(child, true);
	};
	if (node) {
		collect(node, true);
		for (let parent = node.parent; parent; parent = parent.parent) collect(parent, false);
	}
	const schemas = options.events ?? options.schemas?.events;
	const humanOnly = /* @__PURE__ */ new Set();
	const agentSendable = /* @__PURE__ */ new Set();
	for (const transition of transitions) {
		const into = transition.meta?.actor === "human" ? humanOnly : agentSendable;
		into.add(transition.eventType);
		for (const type of expandHandlerType(snapshot, transition.eventType, schemas)) into.add(type);
	}
	for (const eventType of agentSendable) humanOnly.delete(eventType);
	return describeEventTransitions(snapshot, transitions, humanOnly, options);
}
function describeEventTransitions(snapshot, transitions, excludedEventTypes, options) {
	const eventTypes = options.eventTypes;
	const seen = /* @__PURE__ */ new Set();
	const usedToolNames = /* @__PURE__ */ new Set();
	const schemas = options.events ?? options.schemas?.events;
	return transitions.flatMap((transitionDefinition) => {
		const handlerType = transitionDefinition.eventType;
		if (!handlerType) return [];
		const humanHandler = excludedEventTypes.has(handlerType);
		return expandHandlerType(snapshot, handlerType, schemas).flatMap((eventType) => describeAcceptedEvent(eventType, humanHandler, eventType !== handlerType));
	});
	function describeAcceptedEvent(eventType, humanHandler, expanded) {
		if (eventType === "*" || eventType.startsWith("xstate.") || isReservedAgentEvent(eventType) || humanHandler || excludedEventTypes.has(eventType) || eventTypes && !eventTypes.some((pattern) => matchesEventPattern(eventType, pattern)) || seen.has(eventType)) return [];
		seen.add(eventType);
		const toolName = disambiguateEventToolName(sanitizeEventToolName(eventType), eventType, usedToolNames);
		const inputSchema = schemas?.[eventType] ?? (expanded ? (snapshot.machine.schemas?.events)?.[eventType] : void 0);
		return [{
			type: eventType,
			toolName,
			...inputSchema ? { inputSchema } : {}
		}];
	}
}
function expandHandlerType(snapshot, handlerType, schemas) {
	if (handlerType === "*" || !handlerType.endsWith(".*")) return [handlerType];
	const matched = [.../* @__PURE__ */ new Set([...Object.keys(schemas ?? {}), ...Object.keys(snapshot.machine.schemas?.events ?? {})])].filter((type) => !isEventPattern(type) && matchesHandlerDescriptor(type, handlerType));
	return matched.length ? matched : [handlerType];
}
function getHumanEventTypes(snapshot, events) {
	let types = events ? void 0 : humanEventTypesBySnapshot.get(snapshot);
	if (!types) {
		types = /* @__PURE__ */ new Set();
		for (const transition of getNextTransitions(snapshot)) if (transition.meta?.actor === "human") {
			types.add(transition.eventType);
			for (const type of expandHandlerType(snapshot, transition.eventType, events)) types.add(type);
		}
		if (!events) humanEventTypesBySnapshot.set(snapshot, types);
	}
	return types;
}
const humanEventTypesBySnapshot = /* @__PURE__ */ new WeakMap();
// src/decision.ts
function optionsFromPayloads(eventTypes, payloads) {
	return eventTypes.filter((type) => !isEventPattern(type)).flatMap((type) => (payloads[type] ?? [{}]).map((payload) => ({ event: {
		...payload,
		type
	} })));
}
function acceptedDecisionOptions(request, can) {
	if (!request.options) return void 0;
	const payloads = isRecord(request.input) ? request.input.payloads : void 0;
	return (isRecord(payloads) ? optionsFromPayloads(request.events.map((event) => event.type), payloads) : request.options).filter((option) => {
		try {
			return can(option.event);
		} catch {
			return false;
		}
	});
}
function findDecisionOption(options, event) {
	const key = canonicalEventJson(event);
	return options.find((option) => canonicalEventJson(option.event) === key);
}
function decisionOptionIds(options) {
	const taken = /* @__PURE__ */ new Set();
	return options.map(({ event }) => {
		const base = Object.entries(event).filter(([key]) => key !== "type").map(([, value]) => typeof value === "object" ? JSON.stringify(value) : String(value)).reduce((id, value) => `${id}:${value}`, event.type);
		let id = base;
		for (let n = 2; taken.has(id); n++) id = `${base}#${n}`;
		taken.add(id);
		return id;
	});
}
function decideRequestFromInput(input) {
	const allowedEventTypes = resolveAllowedEventTypes(input.allowedEvents, input) ?? [];
	return {
		kind: "decision",
		id: "",
		name: input.name,
		input,
		model: input.model,
		system: input.system,
		prompt: input.prompt,
		messages: input.messages,
		events: allowedEventTypes.filter((type) => !isEventPattern(type)).map((type) => ({
			type,
			toolName: sanitizeEventToolName(type)
		})),
		...input.payloads ? { options: optionsFromPayloads(allowedEventTypes, input.payloads) } : {},
		attempts: [],
		temperature: input.temperature,
		maxOutputTokens: input.maxOutputTokens,
		topP: input.topP,
		topK: input.topK,
		seed: input.seed,
		stopSequences: input.stopSequences,
		metadata: input.metadata,
		maxRetries: input.maxRetries
	};
}
function decideActorWithExecutor(execute) {
	const logic = createAsyncLogic({ run: async ({ input, signal }) => {
		if (!execute) throw new Error(`'${DECIDE_ACTOR}' has no host execution. Provide an implementation with machine.provide({ actors: { '${DECIDE_ACTOR}': ... } }) or resolve the returned agent request with resolveDecision(...).`);
		const resolvedEventTypes = resolveAllowedEventTypes(input.allowedEvents, input);
		if (resolvedEventTypes === void 0) throw new Error(`'${DECIDE_ACTOR}' input has omitted \`allowedEvents\`, which means "all currently-legal events" — but that requires a snapshot-aware host (createAgentRuntime) to resolve. Under a bare createActor(...), declare \`allowedEvents\` explicitly to use this actor here.`);
		if (resolvedEventTypes.some(isEventPattern)) throw new Error(`'${DECIDE_ACTOR}' input uses wildcard \`allowedEvents\` patterns, which expand against the live snapshot — that requires a snapshot-aware host (createAgentRuntime). Under a bare createActor(...), list event types explicitly.`);
		return resolveDecision(decideRequestFromInput(input), { decide: execute }, {
			maxRetries: input.maxRetries ?? 2,
			signal
		});
	} });
	return Object.assign(logic, {
		kind: "statelyai.decisionLogic",
		maxRetries: 2,
		request: decideRequestFromInput,
		allowedEventTypes: (input) => resolveAllowedEventTypes(input.allowedEvents, input),
		withExecutor: (nextExecute) => decideActorWithExecutor(nextExecute)
	});
}
function createDecideActor() {
	return decideActorWithExecutor();
}
function resolveAllowedEventTypes(allowedEvents, input) {
	if (allowedEvents === void 0) return;
	const resolved = typeof allowedEvents === "function" ? allowedEvents({ input }) : allowedEvents;
	return typeof resolved === "string" ? [resolved] : resolved;
}
function createDecisionLogic(config, execute) {
	const maxRetries = config.maxRetries ?? 2;
	const request = (input) => {
		const parsedInput = config.schemas ? validateSchemaSync(config.schemas.input, input) : input;
		const args = { input: parsedInput };
		const allowedEventTypes = resolveAllowedEventTypes(config.allowedEvents, parsedInput);
		return {
			kind: "decision",
			id: "",
			name: resolveTextLogicValue(config.name, args),
			input: parsedInput,
			model: resolveTextLogicValue(config.model, args),
			system: resolveTextLogicValue(config.system, args),
			prompt: resolveTextLogicValue(config.prompt, args),
			messages: resolveTextLogicValue(config.messages, args),
			events: (allowedEventTypes ?? []).map((type) => ({
				type,
				toolName: sanitizeEventToolName(type)
			})),
			attempts: [],
			temperature: resolveTextLogicValue(config.temperature, args),
			maxOutputTokens: resolveTextLogicValue(config.maxOutputTokens, args),
			topP: resolveTextLogicValue(config.topP, args),
			topK: resolveTextLogicValue(config.topK, args),
			seed: resolveTextLogicValue(config.seed, args),
			stopSequences: resolveTextLogicValue(config.stopSequences, args),
			metadata: resolveTextLogicValue(config.metadata, args)
		};
	};
	const logic = createAsyncLogic({ run: async ({ input, signal }) => {
		if (!execute) throw new Error("Decision logic has no host execution. Pass an executor as the second argument to createDecisionLogic(...), provide a runtime adapter, or bind it through createAgentRuntime/provideExecutors, or call resolveDecision from your host.");
		const allowedEventTypes = resolveAllowedEventTypes(config.allowedEvents, input);
		if (allowedEventTypes === void 0) throw new Error("Decision logic has omitted `allowedEvents`, which means \"all currently-legal events\" — but that requires a snapshot-aware host (createAgentRuntime) to resolve. Under a bare createActor(...), declare `allowedEvents` explicitly on this logic to use it here.");
		if (allowedEventTypes.some(isEventPattern)) throw new Error("Decision logic uses wildcard `allowedEvents` patterns, which expand against the live snapshot — that requires a snapshot-aware host (createAgentRuntime). Under a bare createActor(...), list event types explicitly.");
		return resolveDecision(request(input), { decide: execute }, {
			maxRetries,
			signal
		});
	} });
	const decisionLogic = Object.assign(logic, {
		kind: "statelyai.decisionLogic",
		maxRetries,
		request,
		allowedEventTypes: (input) => resolveAllowedEventTypes(config.allowedEvents, input),
		withExecutor(nextExecute) {
			return createDecisionLogic(config, nextExecute);
		}
	});
	if (execute) executorBoundLogics.add(decisionLogic);
	return decisionLogic;
}
function isDecisionLogic(value) {
	return !!value && typeof value === "object" && value.kind === "statelyai.decisionLogic" && typeof value.request === "function";
}
function createDecisionRequest(options) {
	const { id, name, events, attempts, ...rest } = options;
	return {
		...rest,
		kind: "decision",
		id: id ?? name ?? "decision",
		...name === void 0 ? {} : { name },
		events: dedupeToolNames(events.map((event) => typeof event === "string" ? {
			type: event,
			toolName: sanitizeEventToolName(event)
		} : event)),
		attempts: attempts ?? []
	};
}
function dedupeToolNames(candidates) {
	const taken = /* @__PURE__ */ new Set();
	return candidates.map((candidate) => {
		if (candidate.toolName === void 0) return candidate;
		let toolName = candidate.toolName;
		for (let n = 2; taken.has(toolName); n++) {
			const suffix = `_${n}`;
			toolName = `${candidate.toolName.slice(0, 64 - suffix.length)}${suffix}`;
		}
		taken.add(toolName);
		return toolName === candidate.toolName ? candidate : {
			...candidate,
			toolName
		};
	});
}
const DECISION_FAILURES = /* @__PURE__ */ new Set([
	"unknown-event",
	"invalid-payload",
	"rejected-by-guard"
]);
var AgentDecisionExhaustedError = class extends AgentError {
	attempts;
	constructor(attempts) {
		super("decision-exhausted", `Decision exhausted after ${attempts.length} attempt${attempts.length === 1 ? "" : "s"}: ` + attempts.map((attempt) => attempt.reason).join("; "));
		this.name = "AgentDecisionExhaustedError";
		this.attempts = attempts;
	}
};
function renderDecisionAttempts(request) {
	const choices = (request.options ? decisionOptionIds(request.options) : request.events.map((event) => event.type)).join(", ") || "(none)";
	return request.attempts.map((attempt) => userMessage(`Your previous choice failed: ${attempt.reason}. Choose again from: ${choices}`));
}
async function resolveDecision(request, executors, options = {}) {
	if (typeof executors?.decide !== "function") throw new AgentError("missing-decide-executor", "resolveDecision(request, executors, ...) takes the EXECUTOR SET (the same object executeAgentRequest takes), and this one has no 'decide' function. Build one with createAiSdkExecutors({ models }), or pass { decide }.");
	const executor = executors.decide;
	const maxRetries = options.maxRetries ?? 2;
	const attempts = [];
	const eventsByType = new Map(request.events.map((event) => [event.type, event]));
	if (request.options !== void 0 && request.options.length === 0) {
		const error = new AgentDecisionExhaustedError([]);
		error.message = `Decision '${request.name ?? (request.id || "agent.decide")}' has no offered option the current snapshot accepts; no model call was made.`;
		throw error;
	}
	for (let attempt = 0; attempt <= maxRetries; attempt++) {
		options.signal?.throwIfAborted();
		const result = await executor({
			...request,
			name: request.name ?? (request.id || "agent.decide"),
			attempts: [...attempts]
		}, {
			...options.signal !== void 0 ? { signal: options.signal } : {},
			...request.id ? { requestId: request.id } : {},
			...options.callKey !== void 0 ? { callKey: `${options.callKey}.${attempt}` } : {}
		});
		const rejected = result?.rejected;
		if (rejected !== void 0) {
			if (!isRecord(rejected) || typeof rejected.reason !== "string" || !DECISION_FAILURES.has(rejected.failure) || rejected.event !== void 0 && (!isRecord(rejected.event) || typeof rejected.event.type !== "string")) throw new Error(`decide executor's \`rejected\` must be { failure: 'unknown-event' | 'invalid-payload' | 'rejected-by-guard', reason: string, event?: { type: string } }; got ${JSON.stringify(rejected)}.`);
			const { failure, reason, event } = rejected;
			attempts.push({
				...event ? { event } : {},
				failure,
				reason
			});
			continue;
		}
		if (!result || typeof result !== "object" || typeof result.event !== "object" || result.event === null || typeof result.event.type !== "string") throw new Error(`decide executor must return { event: { type: string, ... } }; got ${JSON.stringify(result)}. Wrap the chosen event: return { event: { type: 'SAFE' } }.`);
		const event = result.event;
		const descriptor = eventsByType.get(event.type);
		if (!descriptor) {
			attempts.push({
				event,
				failure: "unknown-event",
				reason: `'${event.type}' is not among the currently allowed events: ${request.events.map((candidate) => candidate.type).join(", ") || "(none)"}.`
			});
			continue;
		}
		let validatedEvent = event;
		if (descriptor.inputSchema) {
			const { type, ...payload } = event;
			try {
				validatedEvent = {
					...validateSchemaSync(descriptor.inputSchema, payload),
					type
				};
			} catch (error) {
				attempts.push({
					event,
					failure: "invalid-payload",
					reason: `'${event.type}' payload failed validation: ${error instanceof Error ? error.message : String(error)}`
				});
				continue;
			}
		}
		if (request.options && !findDecisionOption(request.options, event) && !findDecisionOption(request.options, validatedEvent)) {
			attempts.push({
				event: validatedEvent,
				failure: "rejected-by-guard",
				reason: `${JSON.stringify(validatedEvent)} matched no offered option: ${decisionOptionIds(request.options).join(", ") || "(none)"}.`
			});
			continue;
		}
		if (options.canTake?.(validatedEvent) === false) {
			attempts.push({
				event: validatedEvent,
				failure: "rejected-by-guard",
				reason: `'${validatedEvent.type}' is not currently takeable (guard rejected it).`
			});
			continue;
		}
		return validatedEvent;
	}
	throw new AgentDecisionExhaustedError(attempts);
}
export { matchesHandlerDescriptor as _, createDecisionRequest as a, renderDecisionAttempts as c, AgentInvalidEventPayloadError as d, getAcceptedEvents as f, matchesEventPattern as g, isEventPattern as h, createDecisionLogic as i, resolveAllowedEventTypes as l, getHumanEventTypes as m, acceptedDecisionOptions as n, decisionOptionIds as o, getActEvents as p, createDecideActor as r, isDecisionLogic as s, AgentDecisionExhaustedError as t, resolveDecision as u, parseAgentEvent as v };
