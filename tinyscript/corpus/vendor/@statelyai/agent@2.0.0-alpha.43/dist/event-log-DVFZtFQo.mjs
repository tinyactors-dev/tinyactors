import { restoreActor } from "xstate/persist";
import { createAsyncLogic, initialTransition, isMachineSnapshot, transition } from "xstate";
// src/errors.ts
var AgentError = class extends Error {
	code;
	constructor(code, message, options) {
		super(message, options);
		this.name = "AgentError";
		this.code = code;
	}
};
var AgentTruncatedError = class extends AgentError {
	requestName;
	requestId;
	partialOutput;
	constructor(message, options) {
		super("truncated", message, { cause: options.cause });
		this.name = "AgentTruncatedError";
		this.requestName = options.requestName;
		if (options.requestId !== void 0) this.requestId = options.requestId;
		if (options.partialOutput !== void 0) this.partialOutput = options.partialOutput;
	}
};
// src/internal/is-record.ts
function isRecord(value) {
	return typeof value === "object" && value !== null && !Array.isArray(value);
}
function isPlainObject(value) {
	if (typeof value !== "object" || value === null || Array.isArray(value)) return false;
	const prototype = Object.getPrototypeOf(value);
	return prototype === null || Object.getPrototypeOf(prototype) === null;
}
function isError(value) {
	return value instanceof Error || Object.prototype.toString.call(value) === "[object Error]";
}
function canonicalJson(value) {
	return JSON.stringify(value, (_key, item) => isPlainObject(item) ? Object.fromEntries(Object.keys(item).sort().map((key) => [key, item[key]])) : item) ?? "undefined";
}
// src/utils.ts
function getMessageText(message) {
	if (typeof message.content === "string") return message.content;
	const text = [];
	for (const part of message.content) {
		if (part.type === "text") {
			text.push(part.text);
			continue;
		}
		if (part.type !== "tool-result") continue;
		if (part.output.type === "text" || part.output.type === "error-text") text.push(part.output.value);
		else if (part.output.type === "content") text.push(...part.output.value.flatMap((item) => item.type === "text" ? [item.text] : []));
	}
	return text.join("\n");
}
function findNonSerializableContextPaths(context, limit = 5) {
	const paths = [];
	const seen = /* @__PURE__ */ new WeakSet();
	const walk = (value, path) => {
		if (paths.length >= limit) return;
		if (value === null) return;
		const type = typeof value;
		if (type === "string" || type === "number" || type === "boolean") return;
		if (type === "undefined" || type === "bigint" || type === "function" || type === "symbol") {
			paths.push(`${path} (${type})`);
			return;
		}
		const obj = value;
		if (seen.has(obj)) {
			paths.push(`${path} (circular)`);
			return;
		}
		if (Array.isArray(value)) {
			seen.add(obj);
			value.forEach((item, index) => walk(item, `${path}[${index}]`));
			seen.delete(obj);
			return;
		}
		if (isPlainObject(value)) {
			seen.add(obj);
			for (const [key, item] of Object.entries(value)) walk(item, `${path}.${key}`);
			seen.delete(obj);
			return;
		}
		const ctorName = value.constructor?.name ?? "object";
		paths.push(`${path} (${ctorName})`);
	};
	walk(context, "context");
	return paths;
}
function getMachineStructuralHash(machine) {
	return djb2Hex(stableStructuralString(machine.config));
}
function resolveMachineVersion(machine) {
	return machine.version ?? getMachineStructuralHash(machine);
}
const STRUCTURAL_CACHE_KEYS = /* @__PURE__ */ new Set(["_candidateCache"]);
function stableStructuralString(value, seen = /* @__PURE__ */ new WeakSet()) {
	if (value === null) return "null";
	const type = typeof value;
	if (type === "function" || type === "undefined" || type === "symbol") return "";
	if (type === "string") return JSON.stringify(value);
	if (type === "number" || type === "boolean") return String(value);
	if (type === "bigint") return `${value}n`;
	const obj = value;
	if (seen.has(obj)) return "\"[circular]\"";
	seen.add(obj);
	let out;
	if (Array.isArray(value)) out = `[${value.map((item) => stableStructuralString(item, seen)).join(",")}]`;
	else {
		const parts = [];
		for (const key of Object.keys(obj).sort()) {
			const child = obj[key];
			const childType = typeof child;
			if (childType === "function" || childType === "undefined" || childType === "symbol" || STRUCTURAL_CACHE_KEYS.has(key)) continue;
			parts.push(`${JSON.stringify(key)}:${stableStructuralString(child, seen)}`);
		}
		out = `{${parts.join(",")}}`;
	}
	seen.delete(obj);
	return out;
}
function djb2Hex(input) {
	let hash = 5381;
	for (let i = 0; i < input.length; i++) hash = (hash << 5) + hash + input.charCodeAt(i) | 0;
	return (hash >>> 0).toString(16).padStart(8, "0");
}
function userMessage(content) {
	return {
		role: "user",
		content
	};
}
function assistantMessage(content) {
	return {
		role: "assistant",
		content
	};
}
function systemMessage(content) {
	return {
		role: "system",
		content
	};
}
function toolMessage(content) {
	return {
		role: "tool",
		content
	};
}
function getStateMeta(snapshot) {
	const nodes = snapshot.nodes;
	const depthById = new Map(nodes?.map((node) => [node.id, node.path.length]));
	const depth = (id) => depthById.get(id) ?? id.split(".").length;
	const entries = Object.entries(snapshot.getMeta()).filter((entry) => entry[1] != null).sort(([a], [b]) => depth(a) - depth(b) || (a < b ? -1 : a > b ? 1 : 0));
	return Object.assign({}, ...entries.map(([, meta]) => meta));
}
function getStatePath(snapshot) {
	return serializeStateValue(typeof snapshot === "object" && snapshot !== null && "value" in snapshot && ("status" in snapshot || typeof snapshot.matches === "function") ? snapshot.value : snapshot);
}
function serializeStateValue(value) {
	if (typeof value === "string") return value;
	const entries = Object.entries(value).map(([key, child]) => {
		const rendered = serializeStateValue(child);
		if (!rendered) return [key, key];
		return [key, `${key}${rendered.startsWith("{") ? ":" : "."}${rendered}`];
	}).sort(([a], [b]) => a < b ? -1 : a > b ? 1 : 0);
	if (entries.length === 0) return "";
	if (entries.length === 1) return entries[0][1];
	return `{${entries.map(([, rendered]) => rendered).join(",")}}`;
}
function isStandardSchema(value) {
	return typeof value === "object" && value !== null && "~standard" in value;
}
async function getJsonSchema(schema) {
	const jsonSchemaFn = schema?.["~standard"].jsonSchema?.input;
	if (!jsonSchemaFn) return;
	const result = jsonSchemaFn();
	return result instanceof Promise ? await result : result;
}
function getJsonSchemaSync(schema) {
	const jsonSchemaFn = schema?.["~standard"].jsonSchema?.input;
	if (!jsonSchemaFn) return;
	const result = jsonSchemaFn();
	return result instanceof Promise ? void 0 : result;
}
function validateSchemaSync(schema, value) {
	const result = schema["~standard"].validate(value);
	if (result instanceof Promise) throw new Error("Async schema validation is not supported.");
	if (result.issues) throw new Error(result.issues.map((issue) => issue.message).join(", "));
	return result.value;
}
// src/internal/registry.ts
const agentExecutionOptions = /* @__PURE__ */ new WeakMap();
function machineConfigKey(machine) {
	const config = machine?.config;
	return config && typeof config === "object" ? config : void 0;
}
function setAgentExecutionOptions(machine, options) {
	if (!machine || typeof machine !== "object") return;
	agentExecutionOptions.set(machine, options);
	const config = machineConfigKey(machine);
	if (config) agentExecutionOptions.set(config, options);
}
function getAgentExecutionOptions(machine) {
	if (!machine || typeof machine !== "object") return void 0;
	const direct = agentExecutionOptions.get(machine);
	if (direct) return direct;
	const config = machineConfigKey(machine);
	return config ? agentExecutionOptions.get(config) : void 0;
}
const unboundPlaceholderLogics = /* @__PURE__ */ new WeakSet();
const executorBoundLogics = /* @__PURE__ */ new WeakSet();
function missingActor(src) {
	const logic = createAsyncLogic({ run: async () => {
		throw new Error(`'${src}' has no host execution. Provide an implementation with machine.provide({ actors: { '${src}': ... } }).`);
	} });
	unboundPlaceholderLogics.add(logic);
	return logic;
}
function isUnboundPlaceholder(logic) {
	return !!logic && typeof logic === "object" && unboundPlaceholderLogics.has(logic);
}
function getRegisteredAgentExecutionOptions(machine, options) {
	return {
		...getAgentExecutionOptions(machine),
		...options
	};
}
// src/text-logic.ts
const GENERATE_TEXT_ACTOR = "agent.generateText";
const STREAM_TEXT_ACTOR = "agent.streamText";
const DECIDE_ACTOR = "agent.decide";
const ACT_ACTOR = "agent.act";
const AGENT_FINISH_REASONS = /* @__PURE__ */ new Set([
	"stop",
	"length",
	"tool-calls",
	"content-filter",
	"other"
]);
function getCallFinishReason(raw) {
	const value = raw?.finishReason;
	if (typeof value !== "string") return;
	if (value === "error") return "other";
	return AGENT_FINISH_REASONS.has(value) ? value : void 0;
}
function getCallModelCalls(raw) {
	const value = raw?.modelCalls;
	return typeof value === "number" && Number.isInteger(value) && value > 1 ? value : 1;
}
const AGENT_USAGE_TOKEN_FIELDS = [
	"inputTokens",
	"outputTokens",
	"totalTokens",
	"reasoningTokens",
	"cachedInputTokens"
];
function getCallUsage(raw) {
	const usage = raw?.usage;
	if (!usage || typeof usage !== "object") return;
	let out;
	for (const field of AGENT_USAGE_TOKEN_FIELDS) {
		const value = usage[field];
		if (typeof value === "number" && Number.isFinite(value)) (out ??= {})[field] = value;
	}
	return out;
}
function responseMessagesOf(raw) {
	const messages = raw?.messages;
	return Array.isArray(messages) ? dropUndefined(messages) : [];
}
function dropUndefined(value) {
	if (Array.isArray(value)) return value.map(dropUndefined);
	if (isPlainObject(value)) {
		const out = {};
		for (const [key, entry] of Object.entries(value)) if (entry !== void 0) out[key] = dropUndefined(entry);
		return out;
	}
	return value;
}
function textRequestSourceIssue(request) {
	const hasPrompt = typeof request.prompt === "string" && request.prompt.length > 0;
	const hasMessages = Array.isArray(request.messages) && request.messages.length > 0;
	const label = request.name ? ` '${request.name}'` : "";
	if (hasPrompt && hasMessages) return `Agent text request${label} has both a non-empty \`prompt\` and \`messages\` — provide exactly one so the model has a single input source.`;
	if (!hasPrompt && !hasMessages) return `Agent text request${label} has neither a non-empty \`prompt\` nor \`messages\` — provide at least one so the model has something to respond to.`;
}
const agentTextInputSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		if (!value || typeof value !== "object") return { issues: [{ message: "Expected agent text input object" }] };
		const request = value;
		if (typeof request.model !== "string") return { issues: [{ message: "Expected agent text input with a string `model`" }] };
		const issue = textRequestSourceIssue(request);
		if (issue) return { issues: [{ message: issue }] };
		return { value: request };
	}
} };
const passthroughSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		return { value };
	}
} };
const unknownOutputSchema = passthroughSchema;
const stringOutputSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		return typeof value === "string" ? { value } : { issues: [{ message: "Expected string output" }] };
	}
} };
const noInputSchema = passthroughSchema;
function createBuiltinTextActor(src, mode, outputSchema) {
	const logic = createAsyncLogic({ run: async () => {
		throw new Error(`'${src}' has no host execution. Provide an implementation with machine.provide({ actors: { '${src}': ... } }) or execute the returned agent request with executeAgentRequest(...).`);
	} });
	return Object.assign(logic, {
		kind: "statelyai.textLogic",
		mode,
		schemas: {
			input: agentTextInputSchema,
			output: outputSchema
		},
		request(input) {
			return validateSchemaSync(agentTextInputSchema, input);
		},
		async execute(input, executors) {
			const { result: output, raw } = await executeAgentTextRequest(mode, src, validateSchemaSync(agentTextInputSchema, input), executors);
			return {
				result: validateSchemaSync(outputSchema, output),
				messages: responseMessagesOf(raw)
			};
		},
		withExecutor(execute) {
			return createTextLogic({
				mode,
				schemas: {
					input: agentTextInputSchema,
					output: outputSchema
				},
				name: ({ input }) => input.name,
				model: ({ input }) => input.model,
				system: ({ input }) => input.system,
				prompt: ({ input }) => input.prompt,
				messages: ({ input }) => input.messages,
				tools: ({ input }) => input.tools,
				toolChoice: ({ input }) => input.toolChoice,
				includeReasoning: ({ input }) => input.includeReasoning,
				temperature: ({ input }) => input.temperature,
				maxOutputTokens: ({ input }) => input.maxOutputTokens,
				topP: ({ input }) => input.topP,
				topK: ({ input }) => input.topK,
				seed: ({ input }) => input.seed,
				stopSequences: ({ input }) => input.stopSequences,
				maxSteps: ({ input }) => input.maxSteps,
				metadata: ({ input }) => input.metadata
			}, execute);
		}
	});
}
const builtinTextActors = {
	[GENERATE_TEXT_ACTOR]: createBuiltinTextActor(GENERATE_TEXT_ACTOR, "generate", unknownOutputSchema),
	[STREAM_TEXT_ACTOR]: createBuiltinTextActor(STREAM_TEXT_ACTOR, "stream", stringOutputSchema)
};
function parseOutput(schema, output) {
	return validateSchemaSync(schema, output);
}
function resolveTextLogicValue(value, args) {
	return typeof value === "function" ? value(args) : value;
}
function createTextLogic(config, execute) {
	const schemas = {
		input: config.schemas?.input ?? noInputSchema,
		output: config.schemas?.output ?? stringOutputSchema
	};
	const request = (input) => {
		const parsedInput = validateSchemaSync(schemas.input, input);
		const args = { input: parsedInput };
		const name = resolveTextLogicValue(config.name, args);
		const prompt = resolveTextLogicValue(config.prompt, args);
		const messages = resolveTextLogicValue(config.messages, args);
		const sourceIssue = textRequestSourceIssue({
			name,
			prompt,
			messages
		});
		if (sourceIssue) throw new Error(sourceIssue);
		return {
			name,
			input: parsedInput,
			model: resolveTextLogicValue(config.model, args),
			system: resolveTextLogicValue(config.system, args),
			prompt,
			messages,
			tools: resolveTextLogicValue(config.tools, args),
			toolChoice: resolveTextLogicValue(config.toolChoice, args),
			outputSchema: schemas.output,
			includeReasoning: resolveTextLogicValue(config.includeReasoning, args),
			temperature: resolveTextLogicValue(config.temperature, args),
			maxOutputTokens: resolveTextLogicValue(config.maxOutputTokens, args),
			topP: resolveTextLogicValue(config.topP, args),
			topK: resolveTextLogicValue(config.topK, args),
			seed: resolveTextLogicValue(config.seed, args),
			stopSequences: resolveTextLogicValue(config.stopSequences, args),
			maxSteps: resolveTextLogicValue(config.maxSteps, args),
			metadata: resolveTextLogicValue(config.metadata, args)
		};
	};
	const logic = createAsyncLogic({ run: async ({ input, signal, system, self }, enq) => {
		const resolvedRequest = request(input);
		if (!execute) throw new Error("Text logic has no host execution. Pass an executor as the second argument to createTextLogic(...), provide a runtime adapter, or bind it through createAgentRuntime/provideExecutors, or execute the XState effect in your host.");
		const result = await execute({
			input,
			request: resolvedRequest,
			signal,
			system,
			self,
			emit: enq.emit
		});
		const selfId = self?.id;
		const output = await normalizeGeneratorResult(result, typeof selfId === "string" ? selfId : "text logic");
		return {
			result: validateSchemaSync(schemas.output, output),
			messages: responseMessagesOf(result)
		};
	} });
	const textLogic = Object.assign(logic, {
		kind: "statelyai.textLogic",
		mode: config.mode ?? "generate",
		schemas,
		request,
		async execute(input, executors) {
			const { result: output, raw } = await executeAgentTextRequest(config.mode ?? "generate", "textLogic", request(input), executors);
			return {
				result: validateSchemaSync(schemas.output, output),
				messages: responseMessagesOf(raw)
			};
		},
		withExecutor(nextExecute) {
			return createTextLogic(config, nextExecute);
		}
	});
	if (execute) executorBoundLogics.add(textLogic);
	return textLogic;
}
function bindRequestExecutor(logic, executor, info) {
	return logic.withExecutor(async ({ request, signal }) => {
		const { result, messages } = await executor({
			...request,
			tools: request.tools ?? {}
		}, {
			signal,
			onChunk: info?.onChunk
		});
		return {
			result,
			messages
		};
	});
}
function isTextLogic(value) {
	return !!value && typeof value === "object" && value.kind === "statelyai.textLogic" && typeof value.request === "function";
}
function getAgentOutputMode(schema) {
	const jsonSchema = getJsonSchemaSync(schema);
	if (!jsonSchema) return "text";
	if (jsonSchema.type === "object" || jsonSchema.type === "array") return "structured";
	if (jsonSchema.type === void 0 && ("anyOf" in jsonSchema || "oneOf" in jsonSchema || "allOf" in jsonSchema)) return "structured";
	return "text";
}
function providerOutputSchema(inner, options = {}) {
	const includeReasoning = options.reasoning === true;
	const buildJson = (innerJson) => ({
		type: "object",
		properties: {
			...includeReasoning ? { reasoning: { type: "string" } } : {},
			result: innerJson ?? {}
		},
		required: ["result"],
		additionalProperties: false
	});
	return { "~standard": {
		version: 1,
		vendor: "statelyai-agent",
		validate(value) {
			if (!value || typeof value !== "object" || !("result" in value)) return { issues: [{ message: "Expected a { result } object" }] };
			const innerResult = inner["~standard"].validate(value.result);
			if (innerResult instanceof Promise) throw new Error("Async schema validation is not supported.");
			if (innerResult.issues) return innerResult;
			const parsed = { result: innerResult.value };
			const reasoning = value.reasoning;
			if (typeof reasoning === "string") parsed.reasoning = reasoning;
			return { value: parsed };
		},
		jsonSchema: { input: () => {
			const innerJson = inner["~standard"].jsonSchema?.input?.();
			return innerJson instanceof Promise ? innerJson.then(buildJson) : buildJson(innerJson);
		} }
	} };
}
function parseProviderOutput(request, value) {
	if (!request.outputSchema) throw new Error("parseProviderOutput: the request declares no outputSchema.");
	return validateSchemaSync(providerOutputSchema(request.outputSchema, { reasoning: request.includeReasoning }), value);
}
async function executeAgentTextRequest(mode, id, input, executors, tools = {}, info) {
	const request = {
		...input,
		name: input.name ?? id,
		tools: {
			...input.tools,
			...tools
		}
	};
	const sourceIssue = textRequestSourceIssue(request);
	if (sourceIssue) throw new Error(sourceIssue);
	const executor = mode === "stream" ? executors.streamText : executors.generateText;
	if (!executor) throw new Error(`No executor provided for ${mode === "stream" ? "stream" : "generate"} request '${id}'.`);
	const raw = await executor(request, info);
	return {
		result: await normalizeGeneratorResult(raw, id),
		raw
	};
}
async function normalizeGeneratorResult(result, id = "text request") {
	const resolved = await result;
	if (!resolved || typeof resolved !== "object" || !("result" in resolved)) throw invalidGeneratorResult(id);
	return await resolved.result;
}
function invalidGeneratorResult(id) {
	return /* @__PURE__ */ new Error(`Executor for '${id}' returned an invalid result: executors must return { result } (the text string or structured object as \`result\`, plus optional \`messages\`, \`usage\` and other passthrough fields). Wrap a raw SDK result with an adapter such as createAiSdkExecutors.`);
}
// src/internal/restore-snapshot.ts
function restoreMachineSnapshot(machine, persisted) {
	const snapshot = restoreActor(machine, persisted).getSnapshot();
	if (snapshot.status === "error" && persisted?.status !== "error") throw snapshot.error;
	return snapshot;
}
// src/usage.ts
const AGENT_USAGE_EVENT_TYPE = "@agent.usage";
const AGENT_INIT_EVENT_TYPE = "@agent.init";
var AgentEventLogError = class extends AgentError {
	constructor(message) {
		super("invalid-event-log", message);
		this.name = "AgentEventLogError";
	}
};
var NonSerializableAgentEventError = class extends AgentError {
	path;
	valueType;
	constructor(path, valueType) {
		super("non-serializable-event", `Agent event field '${path}' is not JSON-serializable (${valueType}).`);
		this.name = "NonSerializableAgentEventError";
		this.path = path;
		this.valueType = valueType;
	}
};
var AgentReplayDivergenceError = class extends AgentError {
	eventId;
	index;
	kind;
	expected;
	actual;
	constructor(eventId, index, kind, expected, actual) {
		super("replay-diverged", kind === "missing-verification" ? `Replay entry '${eventId}' at index ${index} has no recorded verification hash.` : `Replay diverged after '${eventId}' at index ${index}: expected state hash '${expected}', got '${actual}'.`);
		this.eventId = eventId;
		this.index = index;
		this.kind = kind;
		this.expected = expected;
		this.actual = actual;
		this.name = "AgentReplayDivergenceError";
	}
};
var AgentMachineVersionMismatchError = class extends AgentError {
	eventId;
	index;
	expected;
	actual;
	constructor(eventId, index, expected, actual) {
		super("machine-version-mismatch", `Event log entry '${eventId}' at index ${index} targets machine '${actual.machineId}'@'${actual.machineVersion}', expected '${expected.machineId}'@'${expected.machineVersion}'.`);
		this.eventId = eventId;
		this.index = index;
		this.expected = expected;
		this.actual = actual;
		this.name = "AgentMachineVersionMismatchError";
	}
};
function assertNoHiddenKeys(value, path, isOwnKey) {
	const symbols = Object.getOwnPropertySymbols(value);
	if (symbols.length > 0) throw new NonSerializableAgentEventError(`${path}.[${String(symbols[0])}]`, "symbol key");
	const hiddenKey = Object.getOwnPropertyNames(value).find((key) => !isOwnKey?.(key) && !Object.getOwnPropertyDescriptor(value, key)?.enumerable);
	if (hiddenKey !== void 0) throw new NonSerializableAgentEventError(`${path}.${hiddenKey}`, "non-enumerable property");
}
const arrayIndexPattern = /^(?:0|[1-9]\d*)$/;
function assertJsonSerializable(value, path = "entry", ancestors = /* @__PURE__ */ new WeakSet()) {
	if (value === null || typeof value === "string" || typeof value === "boolean") return;
	if (typeof value === "number") {
		if (!Number.isFinite(value) || Object.is(value, -0)) throw new NonSerializableAgentEventError(path, Object.is(value, -0) ? "-0" : String(value));
		return;
	}
	if (typeof value !== "object") throw new NonSerializableAgentEventError(path, typeof value);
	if (ancestors.has(value)) throw new NonSerializableAgentEventError(path, "circular reference");
	ancestors.add(value);
	try {
		if (Array.isArray(value)) {
			for (let index = 0; index < value.length; index++) {
				if (!Object.hasOwn(value, index)) throw new NonSerializableAgentEventError(`${path}[${index}]`, "array hole");
				assertJsonSerializable(value[index], `${path}[${index}]`, ancestors);
			}
			const extraKey = Object.keys(value).find((key) => !arrayIndexPattern.test(key) || Number(key) >= value.length);
			if (extraKey !== void 0) throw new NonSerializableAgentEventError(`${path}.${extraKey}`, "array property");
			assertNoHiddenKeys(value, path, (key) => key === "length" || arrayIndexPattern.test(key));
			return;
		}
		if (!isPlainObject(value)) throw new NonSerializableAgentEventError(path, value.constructor?.name ?? "object");
		assertNoHiddenKeys(value, path);
		for (const [key, child] of Object.entries(value)) assertJsonSerializable(child, `${path}.${key}`, ancestors);
	} finally {
		ancestors.delete(value);
	}
}
function requireNonEmptyString(value, label, qualifier = "") {
	if (typeof value !== "string" || !value) throw new AgentEventLogError(`Agent event ${label} must be a non-empty string${qualifier}.`);
}
function assertAgentLogEntry(entry) {
	if (entry === null || typeof entry !== "object" || Array.isArray(entry)) throw new AgentEventLogError("Agent event entry must be an object.");
	assertJsonSerializable(entry);
	const candidate = entry;
	if (candidate.schemaVersion !== 1) throw new AgentEventLogError(`Unsupported agent event schema version '${String(candidate.schemaVersion)}'; expected '1'.`);
	if (!Number.isInteger(candidate.index) || candidate.index < 0) throw new AgentEventLogError(`Agent event entry.index must be a non-negative integer; got ${String(candidate.index)}.`);
	for (const field of ["id", "machineVersion"]) requireNonEmptyString(candidate[field], `entry.${field}`);
	if (typeof candidate.machineId !== "string") throw new AgentEventLogError(`Agent event entry.machineId must be a string; got ${String(candidate.machineId)}.`);
	if (typeof candidate.recordedAt !== "string" || !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})$/.test(candidate.recordedAt) || Number.isNaN(Date.parse(candidate.recordedAt))) throw new AgentEventLogError(`Agent event entry.recordedAt is not RFC 3339: '${String(candidate.recordedAt)}'.`);
	if (candidate.event === null || typeof candidate.event !== "object" || Array.isArray(candidate.event) || typeof candidate.event.type !== "string" || !candidate.event.type) throw new AgentEventLogError("Agent event entry.event requires a non-empty string type.");
	if (candidate.causationId !== void 0) requireNonEmptyString(candidate.causationId, "entry.causationId", " when present");
	if (candidate.metadata !== void 0 && (candidate.metadata === null || typeof candidate.metadata !== "object" || Array.isArray(candidate.metadata))) throw new AgentEventLogError("Agent event entry.metadata must be an object when present.");
	if (candidate.verification !== void 0 && (candidate.verification === null || typeof candidate.verification !== "object" || typeof candidate.verification.stateHash !== "string" || !candidate.verification.stateHash)) throw new AgentEventLogError("Agent event entry.verification requires a non-empty stateHash string.");
	if (candidate.attempts !== void 0) assertLogAttempts(candidate.attempts);
	if (candidate.decidedBy !== void 0) requireNonEmptyString(candidate.decidedBy, "entry.decidedBy", " when present");
	if (candidate.ignored !== void 0 && candidate.ignored !== true) throw new AgentEventLogError("Agent event entry.ignored must be true when present.");
	if (candidate.actorPath !== void 0 && (!Array.isArray(candidate.actorPath) || candidate.actorPath.length === 0 || !candidate.actorPath.every((id) => typeof id === "string" && id !== ""))) throw new AgentEventLogError("Agent event entry.actorPath must be a non-empty array of invoke ids when present.");
}
function assertLogAttempts(attempts) {
	if (!Array.isArray(attempts) || !attempts.every((attempt) => attempt !== null && typeof attempt === "object" && typeof attempt.failure === "string" && typeof attempt.reason === "string")) throw new AgentEventLogError("Agent event entry.attempts requires an array of { failure, reason } objects.");
}
function isJsonSerializable(value) {
	try {
		assertJsonSerializable(value);
		return true;
	} catch {
		return false;
	}
}
const DECISION_EXHAUSTED_CODE = "decision-exhausted";
function exhaustedAttemptsOf(error) {
	if (error.code !== DECISION_EXHAUSTED_CODE) return void 0;
	const attempts = error.attempts;
	return Array.isArray(attempts) && isJsonSerializable(attempts) ? attempts : void 0;
}
const NORMALIZED_ERROR_KEY = "@error";
function normalizeEventErrors(value, seen = /* @__PURE__ */ new WeakMap()) {
	if (isError(value)) {
		const normalized = {
			name: value.name,
			message: value.message,
			[NORMALIZED_ERROR_KEY]: true
		};
		seen.set(value, normalized);
		if (value.cause !== void 0) normalized.cause = normalizeEventErrors(value.cause, seen);
		const code = value.code;
		if (typeof code === "string" || typeof code === "number" && Number.isFinite(code)) normalized.code = code;
		if (code === DECISION_EXHAUSTED_CODE) {
			const attempts = exhaustedAttemptsOf(value);
			if (attempts !== void 0) normalized.attempts = structuredClone(attempts);
		}
		return normalized;
	}
	if (value === null || typeof value !== "object") return value;
	const existing = seen.get(value);
	if (existing !== void 0) return existing;
	if (Array.isArray(value)) {
		const result = [];
		seen.set(value, result);
		for (const item of value) result.push(normalizeEventErrors(item, seen));
		return result;
	}
	if (!isPlainObject(value)) return value;
	const result = {};
	seen.set(value, result);
	for (const [key, item] of Object.entries(value)) result[key] = normalizeEventErrors(item, seen);
	return result;
}
const SNAPSHOT_VOLATILE_KEYS = /* @__PURE__ */ new Set([
	"sessionId",
	"_nextTimerId",
	"_nextTimerOccurrence",
	"nextTimerOccurrence",
	"_nextActorIds"
]);
const CHILD_VOLATILE_KEYS = /* @__PURE__ */ new Set(["sessionId"]);
const TIMER_VOLATILE_KEYS = /* @__PURE__ */ new Set(["scheduledAt", "occurrence"]);
function positionOf(parent, key) {
	if (parent === "snapshot") return key === "children" ? "children" : key === "timers" ? "timers" : "data";
	if (parent === "children") return "child";
	if (parent === "child") return key === "snapshot" ? "snapshot" : "data";
	return "data";
}
function canonicalizeForHash(value, seen = /* @__PURE__ */ new WeakSet(), position = "snapshot") {
	if (value === void 0) return "[undefined]";
	if (typeof value === "function") return "[function]";
	if (typeof value === "bigint") return `[bigint:${String(value)}]`;
	if (typeof value === "symbol") return `[symbol:${String(value)}]`;
	if (value === null || typeof value !== "object") return value;
	if (value instanceof Date) return `[Date:${value.toISOString()}]`;
	if (isError(value)) {
		if (seen.has(value)) return "[circular]";
		seen.add(value);
		try {
			return {
				errorName: value.name,
				message: value.message,
				...value.cause !== void 0 ? { cause: canonicalizeForHash(value.cause, seen, "data") } : {}
			};
		} finally {
			seen.delete(value);
		}
	}
	if (seen.has(value)) return "[circular]";
	seen.add(value);
	try {
		if (value instanceof Set) return [...value].map((item) => canonicalizeForHash(item, seen, "data")).sort((a, b) => stableJson(a).localeCompare(stableJson(b)));
		if (value instanceof Map) return [...value.entries()].map(([key, item]) => [canonicalizeForHash(key, seen, "data"), canonicalizeForHash(item, seen, "data")]).sort(([a], [b]) => stableJson(a).localeCompare(stableJson(b)));
		if (Array.isArray(value)) {
			const itemPosition = position === "timers" ? "timer" : "data";
			return value.map((item) => canonicalizeForHash(item, seen, itemPosition));
		}
		const volatileKeys = position === "snapshot" ? SNAPSHOT_VOLATILE_KEYS : position === "child" ? CHILD_VOLATILE_KEYS : position === "timer" ? TIMER_VOLATILE_KEYS : void 0;
		const result = Object.create(null);
		for (const key of Object.keys(value).sort()) {
			if (volatileKeys?.has(key)) continue;
			const child = value[key];
			if (child === void 0) continue;
			result[key] = canonicalizeForHash(child, seen, positionOf(position, key));
		}
		return result;
	} finally {
		seen.delete(value);
	}
}
function canonicalEventJson(event) {
	return stableJson(canonicalizeForHash(event, /* @__PURE__ */ new Set(), "data"));
}
function stableJson(value) {
	return JSON.stringify(sortJson(value));
}
function sortJson(value) {
	if (Array.isArray(value)) return value.map(sortJson);
	if (value && typeof value === "object") return Object.fromEntries(Object.keys(value).sort().map((key) => [key, sortJson(value[key])]));
	return value;
}
function getSnapshotStateHash(snapshot) {
	return djb2Hex(stableJson(canonicalizeForHash(snapshot)));
}
function machineIdOf(machine) {
	return machine.config.id ?? machine.id;
}
function toPersisted(machine, snapshot) {
	return typeof snapshot.matches === "function" ? machine.getPersistedSnapshot(snapshot) : snapshot;
}
function normalizeDoneActorEvent(event) {
	if (event.type !== DONE_ACTOR_EVENT_TYPE) return event;
	const { output, ...rest } = event;
	return output === void 0 ? rest : event;
}
function createReplayEntry(machine, entries, event, options = {}) {
	const index = entries.length;
	const machineVersion = options.machineVersion ?? resolveMachineVersion(machine);
	const entry = {
		schemaVersion: 1,
		id: options.id ?? `evt_${String(index).padStart(8, "0")}`,
		index,
		recordedAt: options.recordedAt ?? (/* @__PURE__ */ new Date()).toISOString(),
		machineId: machineIdOf(machine),
		machineVersion,
		event: normalizeDoneActorEvent(pruneUndefined(normalizeEventErrors(event))),
		...options.causationId !== void 0 ? { causationId: options.causationId } : {},
		...options.metadata !== void 0 ? { metadata: options.metadata } : {},
		...options.attempts !== void 0 && options.attempts.length > 0 ? { attempts: options.attempts } : {},
		...options.decidedBy !== void 0 ? { decidedBy: options.decidedBy } : {},
		...options.actorPath !== void 0 ? { actorPath: [...options.actorPath] } : {}
	};
	assertAgentLogEntry(entry);
	if (entry.attempts !== void 0) entry.attempts = structuredClone(entry.attempts);
	if (options.verification !== false) entry.verification = { stateHash: getSnapshotStateHash(options.snapshot ? toPersisted(machine, options.snapshot) : replay(machine, [...entries, entry], {
		machineVersion,
		verify: false
	}).persistedSnapshot) };
	return entry;
}
function pruneUndefined(value, ancestors = /* @__PURE__ */ new WeakSet()) {
	if (value === null || typeof value !== "object") return value;
	if (ancestors.has(value)) return value;
	if (Array.isArray(value)) {
		ancestors.add(value);
		const result = value.map((item) => pruneUndefined(item, ancestors));
		ancestors.delete(value);
		return result;
	}
	if (!isPlainObject(value)) return value;
	ancestors.add(value);
	const result = {};
	for (const [key, child] of Object.entries(value)) {
		if (child === void 0) continue;
		result[key] = pruneUndefined(child, ancestors);
	}
	ancestors.delete(value);
	return result;
}
function initEntry(machine, init = {}, options = {}) {
	const hasSnapshot = init.snapshot !== void 0;
	if (hasSnapshot && init.input !== void 0) throw new AgentEventLogError("initEntry accepts exactly one of `input` (fresh start) or `snapshot` (continuation).");
	return createReplayEntry(machine, [], {
		type: AGENT_INIT_EVENT_TYPE,
		...hasSnapshot ? { snapshot: pruneUndefined(init.snapshot) } : init.input !== void 0 ? { input: init.input } : {}
	}, options);
}
function isInitEntry(entry) {
	return entry?.event?.type === AGENT_INIT_EVENT_TYPE;
}
function isSnapshotInitEntry(entry) {
	return isInitEntry(entry) && entry.event.snapshot !== void 0;
}
function getLogExecutionId(entries) {
	const executionId = (entries.find((entry) => isInitEntry(entry))?.metadata)?.executionId;
	return typeof executionId === "string" ? executionId : void 0;
}
function validateReplayEntries(entries, options = {}) {
	if (entries.length === 0) return;
	const reference = entries.find((entry) => !isSnapshotInitEntry(entry)) ?? entries[0];
	const expected = options.machine ? {
		machineId: machineIdOf(options.machine),
		machineVersion: options.machineVersion ?? resolveMachineVersion(options.machine)
	} : {
		machineId: reference.machineId,
		machineVersion: options.machineVersion ?? reference.machineVersion
	};
	const ids = /* @__PURE__ */ new Set();
	for (let index = 0; index < entries.length; index++) {
		const entry = entries[index];
		assertAgentLogEntry(entry);
		if (entry.index !== index) throw new AgentEventLogError(`Event log must be contiguous from index 0; found entry.index ${entry.index} at position ${index}.`);
		if (ids.has(entry.id)) throw new AgentEventLogError(`Event log contains duplicate entry id '${entry.id}'.`);
		ids.add(entry.id);
		if (index === 0 && !isInitEntry(entry)) throw new AgentEventLogError(`Event log must start with the reserved '${AGENT_INIT_EVENT_TYPE}' entry; found '${entry.event.type}'.`);
		if (index > 0 && isInitEntry(entry)) throw new AgentEventLogError(`Event log has a second '${AGENT_INIT_EVENT_TYPE}' entry at index ${index}.`);
		const versionMatches = entry.machineVersion === expected.machineVersion;
		if (entry.machineId !== expected.machineId || !versionMatches && !isSnapshotInitEntry(entry)) throw new AgentMachineVersionMismatchError(entry.id, entry.index, expected, {
			machineId: entry.machineId,
			machineVersion: entry.machineVersion
		});
	}
}
function forkEventLog(entries, upToIndex) {
	if (!Number.isInteger(upToIndex) || upToIndex < 1 || upToIndex > entries.length) throw new AgentEventLogError(`forkEventLog: upToIndex must be an integer in [1, ${entries.length}]; got ${String(upToIndex)}.`);
	const forked = entries.slice(0, upToIndex);
	if (!isInitEntry(forked[0])) throw new AgentEventLogError(`forkEventLog: the forked prefix must start with the reserved '${AGENT_INIT_EVENT_TYPE}' entry.`);
	const [init, ...rest] = forked;
	const parentExecutionId = getLogExecutionId(forked);
	const forkedFrom = {
		...parentExecutionId !== void 0 ? { executionId: parentExecutionId } : {},
		logIndex: upToIndex
	};
	return [{
		...init,
		metadata: {
			...init.metadata,
			executionId: crypto.randomUUID(),
			forkedFrom
		}
	}, ...rest];
}
const DONE_ACTOR_EVENT_TYPE = "xstate.done.actor";
const ERROR_ACTOR_EVENT_TYPE = "xstate.error.actor";
function toEvents(history) {
	if (!history) return [];
	return history.map((item) => {
		const candidate = item;
		return candidate?.schemaVersion === 1 && typeof candidate.index === "number" && candidate.event !== null && typeof candidate.event === "object" ? candidate.event : item;
	});
}
function agentCallSite(actorPath, siteId) {
	return [...actorPath, siteId].map((id) => id.replaceAll("%", "%25").replaceAll("/", "%2F")).join("/");
}
function agentCallOccurrence(history, siteId, actorPath = []) {
	let count = 0;
	const decided = /* @__PURE__ */ new Set();
	const site = agentCallSite(actorPath, siteId);
	for (const item of history ?? []) {
		const event = toEvents([item])[0];
		const entry = event === item ? void 0 : item;
		if (entry?.decidedBy !== void 0) {
			const { decidedBy } = entry;
			if (decidedBy.slice(0, decidedBy.lastIndexOf("#")) === site) decided.add(decidedBy);
			continue;
		}
		if ((event.type === DONE_ACTOR_EVENT_TYPE || event.type === ERROR_ACTOR_EVENT_TYPE) && event.actorId === siteId && (entry?.actorPath ?? []).join("\0") === actorPath.join("\0")) count++;
	}
	return count + decided.size + 1;
}
function getUsageFromEvents(entries) {
	const totals = {};
	for (const event of toEvents(entries)) {
		if (event.type !== "@agent.usage") continue;
		const usage = event.usage;
		if (!usage || typeof usage !== "object") continue;
		for (const field of AGENT_USAGE_TOKEN_FIELDS) {
			const value = usage[field];
			if (typeof value === "number" && Number.isFinite(value)) totals[field] = (totals[field] ?? 0) + value;
		}
	}
	return totals;
}
function getDecisionAttempts(entries) {
	const found = [];
	for (const entry of entries) {
		const { type } = entry.event;
		if (entry.attempts !== void 0 && entry.attempts.length > 0) {
			found.push({
				index: entry.index,
				eventType: type,
				attempts: entry.attempts
			});
			continue;
		}
		if (type.startsWith(ERROR_ACTOR_EVENT_TYPE)) {
			const error = entry.event.error;
			if (error?.code === DECISION_EXHAUSTED_CODE && Array.isArray(error.attempts) && error.attempts.length > 0) found.push({
				index: entry.index,
				eventType: type,
				attempts: error.attempts
			});
		}
	}
	return found;
}
function rebindActorSession(event, snapshot, sessions) {
	const actorEvent = event;
	if (typeof actorEvent.actorId !== "string" || typeof actorEvent.sessionId !== "string") return event;
	const key = `${actorEvent.actorId}\0${actorEvent.sessionId}`;
	let sessionId = sessions.get(key);
	if (!sessionId) {
		const child = snapshot.children[actorEvent.actorId];
		if (typeof child?.sessionId !== "string") return event;
		sessionId = child.sessionId;
		sessions.set(key, sessionId);
	}
	return {
		...event,
		sessionId
	};
}
function restoreJournaledEvent(event) {
	if (event.type === DONE_ACTOR_EVENT_TYPE && !Object.hasOwn(event, "output")) return {
		...event,
		output: void 0
	};
	if (event.type.startsWith(ERROR_ACTOR_EVENT_TYPE)) {
		const error = event.error;
		if (isNormalizedError(error)) return {
			...event,
			error: toError(error)
		};
	}
	return event;
}
function isNormalizedError(value) {
	return isPlainObject(value) && value[NORMALIZED_ERROR_KEY] === true && typeof value.name === "string" && typeof value.message === "string";
}
function toError(normalized) {
	const { name, message, cause, [NORMALIZED_ERROR_KEY]: _marker, ...rest } = normalized;
	const error = new Error(message, cause === void 0 ? void 0 : { cause: isNormalizedError(cause) ? toError(cause) : cause });
	error.name = name;
	return Object.assign(error, rest);
}
function countStarts(before, after, path, starts) {
	const known = /* @__PURE__ */ new Set();
	const collect = (snapshot) => {
		for (const ref of Object.values(snapshot.children ?? {})) {
			if (ref === void 0) continue;
			known.add(ref.sessionId);
			const childSnapshot = ref.getSnapshot();
			if (isMachineSnapshot(childSnapshot)) collect(childSnapshot);
		}
	};
	if (before !== void 0) collect(before);
	const walk = (snapshot, at) => {
		for (const [id, ref] of Object.entries(snapshot.children ?? {})) {
			if (ref === void 0) continue;
			const site = agentCallSite(at, id);
			if (!known.has(ref.sessionId)) starts.set(site, (starts.get(site) ?? 0) + 1);
			const childSnapshot = ref.getSnapshot();
			if (isMachineSnapshot(childSnapshot)) walk(childSnapshot, [...at, id]);
		}
	};
	walk(after, path);
}
function collectSessionRemints(before, after, out) {
	const afterChildren = after.children ?? {};
	for (const [id, old] of Object.entries(before.children ?? {})) {
		const now = afterChildren[id];
		if (old === void 0 || now === void 0) continue;
		out.set(old.sessionId, now.sessionId);
		const oldSnapshot = old.getSnapshot();
		const nowSnapshot = now.getSnapshot();
		if (oldSnapshot?.children && nowSnapshot?.children) collectSessionRemints(oldSnapshot, nowSnapshot, out);
	}
}
function verifyEntry(entry, persisted, mode) {
	if (mode === false) return;
	if (!entry.verification) {
		if (mode === "strict") throw new AgentReplayDivergenceError(entry.id, entry.index, "missing-verification");
		return;
	}
	const actual = getSnapshotStateHash(persisted);
	if (actual !== entry.verification.stateHash) throw new AgentReplayDivergenceError(entry.id, entry.index, "state", entry.verification.stateHash, actual);
}
function replay(machine, entries, options = {}) {
	const fold = foldLog(machine, entries, options);
	return {
		snapshot: fold.snapshot,
		persistedSnapshot: fold.persistedSnapshot
	};
}
function foldLog(machine, entries, options = {}) {
	validateReplayEntries(entries, {
		machine,
		machineVersion: options.machineVersion ?? resolveMachineVersion(machine)
	});
	if (entries.length === 0) throw new AgentEventLogError(`Cannot replay an empty event log; it must start with a '${AGENT_INIT_EVENT_TYPE}' entry.`);
	const initEvent = entries[0].event;
	let snapshot = initEvent.snapshot !== void 0 ? restoreMachineSnapshot(machine, initEvent.snapshot) : initialTransition(machine, initEvent.input)[0];
	let persisted = machine.getPersistedSnapshot(snapshot);
	verifyEntry(entries[0], persisted, options.verify);
	const starts = /* @__PURE__ */ new Map();
	countStarts(void 0, snapshot, [], starts);
	const sessions = /* @__PURE__ */ new Map();
	const sessionsOf = (path) => {
		const key = path.join("\0");
		let map = sessions.get(key);
		if (map === void 0) sessions.set(key, map = /* @__PURE__ */ new Map());
		return map;
	};
	const apply = (entry) => {
		if (entry.actorPath !== void 0) applyToChild(entry, entry.actorPath);
		else {
			const event = restoreJournaledEvent(rebindActorSession(entry.event, snapshot, sessionsOf([])));
			const before = snapshot;
			[snapshot] = transition(machine, snapshot, event);
			countStarts(before, snapshot, [], starts);
		}
		persisted = machine.getPersistedSnapshot(snapshot);
		return persisted;
	};
	const applyToChild = (entry, path) => {
		let child;
		let owner = snapshot;
		for (const id of path) {
			child = owner.children[id];
			const childSnapshot = child?.getSnapshot();
			if (child === void 0 || !isMachineSnapshot(childSnapshot)) throw new AgentEventLogError(`Agent event entry '${entry.id}' (index ${entry.index}) is addressed to child machine '${path.join(" > ")}', which the fold has no machine actor for at that point.`);
			owner = childSnapshot;
		}
		const event = restoreJournaledEvent(rebindActorSession(entry.event, owner, sessionsOf(path)));
		let next;
		try {
			[next] = transition(child.logic, owner, event);
		} catch {
			return;
		}
		countStarts(owner, next, path, starts);
		const root = machine.getPersistedSnapshot(snapshot);
		let holder = root;
		for (const id of path.slice(0, -1)) holder = holder.children[id].snapshot;
		holder.children[path[path.length - 1]].snapshot = child.logic.getPersistedSnapshot(next);
		const before = snapshot;
		snapshot = restoreMachineSnapshot(machine, root);
		const reminted = /* @__PURE__ */ new Map();
		collectSessionRemints(before, snapshot, reminted);
		for (const map of sessions.values()) for (const [recorded, current] of map) {
			const now = reminted.get(current);
			if (now !== void 0) map.set(recorded, now);
		}
	};
	for (let index = 1; index < entries.length; index++) {
		const entry = entries[index];
		verifyEntry(entry, apply(entry), options.verify);
	}
	return {
		get snapshot() {
			return snapshot;
		},
		get persistedSnapshot() {
			return persisted;
		},
		apply,
		starts: (site) => starts.get(site) ?? 0
	};
}
function recordLog(actor) {
	if (actor.getSnapshot().status !== "active") throw new AgentEventLogError("recordLog must be attached before actor.start(): the actor has already finished.");
	const machine = actor.logic;
	const machineVersion = resolveMachineVersion(machine);
	const entries = [];
	let fold;
	let failure;
	const restored = actor._restored ? actor.getPersistedSnapshot() : void 0;
	const record = (event, ignored) => {
		if (fold === void 0) {
			if (event.type !== "xstate.init") throw new AgentEventLogError("recordLog must be attached before actor.start(): it missed the init event.");
			const init = restored ? { snapshot: restored } : { input: event.input };
			entries.push(initEntry(machine, init, { machineVersion }));
			fold = foldLog(machine, entries, {
				machineVersion,
				verify: false
			});
			return;
		}
		const entry = createReplayEntry(machine, entries, event, {
			machineVersion,
			verification: false
		});
		if (ignored) entry.ignored = true;
		entry.verification = { stateHash: getSnapshotStateHash(fold.apply(entry)) };
		entries.push(entry);
	};
	const subscription = actor.system.inspect((inspectionEvent) => {
		if (failure !== void 0 || inspectionEvent.type !== "@xstate.transition" || inspectionEvent.actorRef !== actor) return;
		try {
			record(inspectionEvent.event, inspectionEvent.microsteps.length === 0 && !inspectionEvent.event.type.startsWith("xstate."));
		} catch (error) {
			failure = error;
		}
	});
	return {
		get entries() {
			if (failure !== void 0) throw failure;
			if (entries.length === 0) throw new AgentEventLogError("recordLog has no init entry: the actor has not started, or recordLog was attached after actor.start().");
			return [...entries];
		},
		stop: () => subscription.unsubscribe()
	};
}
export { getMessageText as $, builtinTextActors as A, providerOutputSchema as B, restoreMachineSnapshot as C, GENERATE_TEXT_ACTOR as D, DECIDE_ACTOR as E, getCallUsage as F, getRegisteredAgentExecutionOptions as G, responseMessagesOf as H, isTextLogic as I, setAgentExecutionOptions as J, isUnboundPlaceholder as K, normalizeGeneratorResult as L, getAgentOutputMode as M, getCallFinishReason as N, STREAM_TEXT_ACTOR as O, getCallModelCalls as P, getJsonSchemaSync as Q, parseOutput as R, AGENT_USAGE_EVENT_TYPE as S, AGENT_USAGE_TOKEN_FIELDS as T, executorBoundLogics as U, resolveTextLogicValue as V, getAgentExecutionOptions as W, findNonSerializableContextPaths as X, assistantMessage as Y, getJsonSchema as Z, getUsageFromEvents as _, NonSerializableAgentEventError as a, toolMessage as at, replay as b, assertAgentLogEntry as c, canonicalJson as ct, createReplayEntry as d, isRecord as dt, getStateMeta as et, foldLog as f, AgentError as ft, getSnapshotStateHash as g, getLogExecutionId as h, AgentReplayDivergenceError as i, systemMessage as it, createTextLogic as j, bindRequestExecutor as k, assertJsonSerializable as l, isError as lt, getDecisionAttempts as m, AgentEventLogError as n, isStandardSchema as nt, agentCallOccurrence as o, userMessage as ot, forkEventLog as p, AgentTruncatedError as pt, missingActor as q, AgentMachineVersionMismatchError as r, resolveMachineVersion as rt, agentCallSite as s, validateSchemaSync as st, AGENT_INIT_EVENT_TYPE as t, getStatePath as tt, canonicalEventJson as u, isPlainObject as ut, initEntry as v, ACT_ACTOR as w, validateReplayEntries as x, recordLog as y, parseProviderOutput as z };
