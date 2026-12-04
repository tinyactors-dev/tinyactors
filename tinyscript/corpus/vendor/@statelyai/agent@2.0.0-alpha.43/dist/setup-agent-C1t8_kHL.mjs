import { machineFromJSON, setup } from "xstate";
import { A as builtinTextActors, E as DECIDE_ACTOR, J as setAgentExecutionOptions, S as AGENT_USAGE_EVENT_TYPE, W as getAgentExecutionOptions, ft as AgentError, j as createTextLogic, q as missingActor, st as validateSchemaSync, ut as isPlainObject, w as ACT_ACTOR } from "./event-log-DVFZtFQo.mjs";
import { r as createDecideActor } from "./decision-CqtqNaS8.mjs";
import { r as createActActor } from "./act-CnlYWEfA.mjs";
// src/workflow-config.ts
const DECIDE_SRC = "agent.decide";
const workflowConfigWholeExpressionPattern = /^\{\{\s*([\s\S]*?)\s*\}\}$/;
const workflowConfigTemplateExpressionPattern = /\{\{\s*([\s\S]*?)\s*\}\}/g;
const workflowConfigHasTemplatePattern = /\{\{[\s\S]*?\}\}/;
function toArray(value) {
	return Array.isArray(value) ? value : [value];
}
function evaluateWorkflowConfigPath(expression, scope) {
	const parts = expression.trim().split(".").filter(Boolean);
	let current = scope;
	for (const part of parts) {
		if (!current || typeof current !== "object") return;
		current = current[part];
	}
	return current;
}
function evaluateWorkflowConfigValue(value, scope) {
	if (typeof value === "string") {
		const wholeMatch = value.match(workflowConfigWholeExpressionPattern);
		if (wholeMatch?.[1]) return evaluateWorkflowConfigPath(wholeMatch[1], scope);
		return value.replace(workflowConfigTemplateExpressionPattern, (_match, expression) => {
			const resolved = evaluateWorkflowConfigPath(expression, scope);
			return resolved === void 0 || resolved === null ? "" : String(resolved);
		});
	}
	if (Array.isArray(value)) return value.map((item) => evaluateWorkflowConfigValue(item, scope));
	if (value && typeof value === "object") return Object.fromEntries(Object.entries(value).map(([key, item]) => [key, evaluateWorkflowConfigValue(item, scope)]));
	return value;
}
function createSchemasFromWorkflowConfig(config, compileSchema) {
	return createAgentSchemas({
		context: compileSchema(config.schemas?.context ?? { type: "object" }, "context"),
		events: Object.fromEntries(Object.entries(config.schemas?.events ?? {}).map(([key, schema]) => [key, compileSchema(schema, `event.${key}`)])),
		emitted: Object.fromEntries(Object.entries(config.schemas?.emitted ?? {}).map(([key, schema]) => [key, compileSchema(schema, `emitted.${key}`)])),
		input: compileSchema(config.schemas?.input ?? {}, "input"),
		output: compileSchema(config.schemas?.output ?? {}, "output"),
		meta: compileSchema(config.schemas?.meta ?? {}, "meta")
	});
}
function createRequestsFromWorkflowConfig(config, compileSchema) {
	const resolver = (value) => value === void 0 ? void 0 : ({ input }) => evaluateWorkflowConfigValue(value, { input });
	return Object.fromEntries(Object.entries(config.requests ?? {}).map(([key, request]) => [key, {
		mode: request.mode,
		description: request.description,
		schemas: {
			input: compileSchema(request.input, `${key}.input`),
			output: compileSchema(request.output, `${key}.output`)
		},
		model: ({ input }) => String(evaluateWorkflowConfigValue(request.model, { input }) ?? ""),
		system: resolver(request.system),
		prompt: resolver(request.prompt),
		messages: resolver(request.messages),
		tools: request.tools,
		toolChoice: request.toolChoice,
		includeReasoning: request.includeReasoning,
		temperature: resolver(request.temperature),
		maxOutputTokens: resolver(request.maxOutputTokens),
		topP: resolver(request.topP),
		topK: resolver(request.topK),
		seed: resolver(request.seed),
		stopSequences: resolver(request.stopSequences),
		metadata: resolver(request.metadata)
	}]));
}
function createActorPlaceholdersFromWorkflowConfig(config) {
	return Object.fromEntries(Object.keys(config.actors ?? {}).map((key) => [key, missingActor(key)]));
}
const AGENT_EXPRESSION_LANG = "agent-template";
function containsTemplateExpression(value) {
	if (typeof value === "string") return workflowConfigHasTemplatePattern.test(value);
	if (Array.isArray(value)) return value.some(containsTemplateExpression);
	if (value && typeof value === "object") return Object.values(value).some(containsTemplateExpression);
	return false;
}
function toWorkflowExpression(value) {
	if (!containsTemplateExpression(value)) return value;
	return { "@expr": JSON.stringify(value) };
}
function createWorkflowConfigEvaluator(contextSchema) {
	const decoded = /* @__PURE__ */ new Map();
	const decode = (source) => {
		if (!decoded.has(source)) decoded.set(source, JSON.parse(source));
		return decoded.get(source);
	};
	return ({ source, slot, scope }) => {
		const value = decode(source);
		if (slot === "context") return validateSchemaSync(contextSchema, evaluateWorkflowConfigValue(value, { input: scope.input }));
		return evaluateWorkflowConfigValue(value, {
			context: scope.context,
			event: scope.event,
			input: scope.input
		});
	};
}
function translateWorkflowGuard(guard, translation, location) {
	if (guard === void 0) return;
	if (typeof guard === "string") {
		if (workflowConfigHasTemplatePattern.test(guard)) return { "@expr": JSON.stringify(guard) };
		if (!(guard in translation.guards)) throw new Error(`setupAgent.fromConfig: ${location} references guard '${guard}', which has no implementation. Provide one via fromConfig options: setupAgent.fromConfig(config, { guards: { '${guard}': ({ context, event }) => ... } }).`);
		return { type: guard };
	}
	if (typeof guard === "function") {
		const name = `__fromConfigGuard${Object.keys(translation.syntheticGuards).length}`;
		translation.syntheticGuards[name] = guard;
		return { type: name };
	}
	throw new Error(`setupAgent.fromConfig: ${location} has an unsupported guard value. Use a '{{ ... }}' template string, a named guard reference (string), or a function.`);
}
function translateWorkflowAction(action, translation, location) {
	if (action.assign !== void 0) return {
		type: "@xstate.assign",
		context: toWorkflowExpression(action.assign)
	};
	if (action.emit !== void 0) return {
		type: "@xstate.emit",
		event: toWorkflowExpression(action.emit)
	};
	if (action.type) {
		if (!(action.type in translation.actions)) throw new Error(`setupAgent.fromConfig: ${location} uses named action type '${action.type}', which has no implementation. Provide one via fromConfig options: setupAgent.fromConfig(config, { actions: { '${action.type}': (params) => ... } }).`);
		return {
			type: action.type,
			...action.params !== void 0 ? { params: toWorkflowExpression(action.params) } : {}
		};
	}
	throw new Error(`setupAgent.fromConfig: ${location} action must declare 'assign', 'emit', or 'type'.`);
}
function translateWorkflowTransition(transitionConfig, translation, location) {
	const actionConfigs = transitionConfig.actions ? toArray(transitionConfig.actions) : [];
	const assignConfigs = [...transitionConfig.assign !== void 0 ? [transitionConfig.assign] : [], ...actionConfigs.filter((action) => action.assign !== void 0).map((action) => action.assign)];
	const contextPatch = assignConfigs.length ? toWorkflowExpression(Object.assign({}, ...assignConfigs)) : void 0;
	const actions = actionConfigs.filter((action) => action.assign === void 0).map((action) => translateWorkflowAction(action, translation, location));
	const guard = translateWorkflowGuard(transitionConfig.guard, translation, location);
	return {
		...transitionConfig.target !== void 0 ? { target: transitionConfig.target } : {},
		...guard ? { guard } : {},
		...contextPatch !== void 0 ? { context: contextPatch } : {},
		...actions.length ? { actions } : {},
		...transitionConfig.description !== void 0 ? { description: transitionConfig.description } : {},
		...transitionConfig.reenter !== void 0 ? { reenter: transitionConfig.reenter } : {},
		...transitionConfig.meta !== void 0 ? { meta: transitionConfig.meta } : {}
	};
}
function translateWorkflowTransitions(transitionConfig, translation, location) {
	if (!transitionConfig) return;
	return Array.isArray(transitionConfig) ? transitionConfig.map((candidate) => translateWorkflowTransition(candidate, translation, location)) : translateWorkflowTransition(transitionConfig, translation, location);
}
function addTransitionMatch(transition, matches) {
	if (Array.isArray(transition)) return transition.map((candidate) => addTransitionMatch(candidate, matches));
	return transition ? {
		...transition,
		matches: {
			...transition.matches,
			...matches
		}
	} : void 0;
}
function translateWorkflowInvoke(invokeConfig, translation, stateKey) {
	if (invokeConfig.src === DECIDE_SRC && invokeConfig.onDone !== void 0) throw new Error(`setupAgent.fromConfig: state '${stateKey}' declares an 'onDone' on its 'agent.decide' invoke, which is always a config error. A decision has no output of its own — the chosen event is delivered automatically and handled by the state's 'on' transitions. Remove the 'onDone' (use 'on' for the chosen event; 'onError' still handles retries exhausted).`);
	const location = `state '${stateKey}'`;
	return {
		...invokeConfig.id !== void 0 ? { id: invokeConfig.id } : {},
		src: invokeConfig.src,
		...invokeConfig.input !== void 0 ? { input: toWorkflowExpression(invokeConfig.input) } : {},
		...invokeConfig.onDone !== void 0 ? { onDone: translateWorkflowTransitions(invokeConfig.onDone, translation, location) } : {},
		...invokeConfig.onError !== void 0 ? { onError: translateWorkflowTransitions(invokeConfig.onError, translation, location) } : {}
	};
}
function assertValidTransitionTargets(stateKey, location, transitionConfig, siblingKeys, declaredTargets) {
	if (!transitionConfig) return;
	for (const transition of toArray(transitionConfig)) {
		const targets = transition.target === void 0 ? [] : toArray(transition.target);
		for (const target of targets) {
			if (typeof target !== "string") continue;
			declaredTargets.push(target);
			if (target.startsWith("#") || target.startsWith(".")) continue;
			const head = target.split(".")[0];
			if (!siblingKeys.has(head)) throw new Error(`setupAgent.fromConfig: state '${stateKey}' has a ${location} transition targeting '${target}', which is not a state at that level. Valid targets: ${[...siblingKeys].join(", ") || "(none)"}.`);
		}
	}
}
function assertStateTransitionTargets(stateKey, stateConfig, siblingKeys) {
	const declaredTargets = [];
	const invokes = stateConfig.invoke ? toArray(stateConfig.invoke) : [];
	const sources = [
		...Object.entries(stateConfig.on ?? {}).map(([eventType, transition]) => [`'on.${eventType}'`, transition]),
		...Object.entries(stateConfig.after ?? {}).map(([delay, transition]) => [`'after.${delay}'`, transition]),
		["'always'", stateConfig.always],
		["'onDone'", stateConfig.onDone],
		["'choice'", stateConfig.choice],
		...invokes.flatMap((invoke) => [["invoke 'onDone'", invoke.onDone], ["invoke 'onError'", invoke.onError]])
	];
	for (const [location, transition] of sources) assertValidTransitionTargets(stateKey, location, transition, siblingKeys, declaredTargets);
	return declaredTargets;
}
function translateWorkflowState(stateKey, stateConfig, siblingKeys, path, translation) {
	const location = `state '${stateKey}'`;
	if (stateKey.includes(".")) throw new Error(`setupAgent.fromConfig: state key '${stateKey}' contains a '.', which is reserved as the state-path separator. Rename the state (e.g. '${stateKey.replace(/\./g, "_")}').`);
	const childKeys = new Set(Object.keys(stateConfig.states ?? {}));
	const childPath = [...path, stateKey];
	translation.transitionTargets[childPath.join(".")] = assertStateTransitionTargets(stateKey, stateConfig, siblingKeys);
	const doneStateId = stateConfig.onDone !== void 0 ? [...translation.machineId ? [translation.machineId] : [], ...childPath].join(".") : void 0;
	const translatedOn = {
		...Object.fromEntries(Object.entries(stateConfig.on ?? {}).map(([eventType, transitionConfig]) => [eventType, translateWorkflowTransitions(transitionConfig, translation, location)])),
		...doneStateId ? { "xstate.done.state": addTransitionMatch(translateWorkflowTransitions(stateConfig.onDone, translation, location), { stateId: doneStateId }) } : {}
	};
	return {
		...stateConfig.description !== void 0 ? { description: stateConfig.description } : {},
		...stateConfig.type !== void 0 ? { type: stateConfig.type } : {},
		...stateConfig.initial !== void 0 ? { initial: stateConfig.initial } : {},
		...stateConfig.states !== void 0 ? { states: Object.fromEntries(Object.entries(stateConfig.states).map(([key, child]) => [key, translateWorkflowState(key, child, childKeys, childPath, translation)])) } : {},
		...stateConfig.choice !== void 0 ? { choice: toArray(stateConfig.choice).map((branch) => {
			if (branch.actions !== void 0) throw new Error(`setupAgent.fromConfig: state '${stateKey}' has a 'choice' branch with 'actions', which is not supported. Use 'assign' on the branch, or move the actions to the target state's 'entry'.`);
			const when = translateWorkflowGuard(branch.guard, translation, location);
			return {
				...when ? { when } : {},
				target: branch.target,
				...branch.assign !== void 0 ? { context: toWorkflowExpression(branch.assign) } : {},
				...branch.description !== void 0 ? { description: branch.description } : {},
				...branch.reenter !== void 0 ? { reenter: branch.reenter } : {},
				...branch.meta !== void 0 ? { meta: branch.meta } : {}
			};
		}) } : {},
		...stateConfig.invoke !== void 0 ? { invoke: Array.isArray(stateConfig.invoke) ? stateConfig.invoke.map((invoke) => translateWorkflowInvoke(invoke, translation, stateKey)) : translateWorkflowInvoke(stateConfig.invoke, translation, stateKey) } : {},
		...Object.keys(translatedOn).length ? { on: translatedOn } : {},
		...stateConfig.always !== void 0 ? { always: translateWorkflowTransitions(stateConfig.always, translation, location) } : {},
		...stateConfig.after !== void 0 ? { after: Object.fromEntries(Object.entries(stateConfig.after).map(([delay, transitionConfig]) => [delay, translateWorkflowTransitions(transitionConfig, translation, location)])) } : {},
		...stateConfig.entry !== void 0 ? { entry: toArray(stateConfig.entry).map((action) => translateWorkflowAction(action, translation, location)) } : {},
		...stateConfig.exit !== void 0 ? { exit: toArray(stateConfig.exit).map((action) => translateWorkflowAction(action, translation, location)) } : {},
		...stateConfig.tags !== void 0 ? { tags: stateConfig.tags } : {},
		...stateConfig.output !== void 0 ? { output: toWorkflowExpression(stateConfig.output) } : {},
		...stateConfig.meta !== void 0 ? { meta: stateConfig.meta } : {}
	};
}
function collectTranslatedFinalOutputs(states, outputs = []) {
	for (const state of Object.values(states ?? {})) {
		if (state?.type === "final" && state.output !== void 0) outputs.push(state.output);
		collectTranslatedFinalOutputs(state?.states, outputs);
	}
	return outputs;
}
function translateWorkflowConfig(config, translation) {
	const rootKeys = new Set(Object.keys(config.states));
	const states = Object.fromEntries(Object.entries(config.states).map(([key, state]) => [key, translateWorkflowState(key, state, rootKeys, [], translation)]));
	const json = {
		"@exprLang": AGENT_EXPRESSION_LANG,
		...config.id !== void 0 ? { id: config.id } : {},
		...config.description !== void 0 ? { description: config.description } : {},
		...config.context !== void 0 ? { context: { "@expr": JSON.stringify(config.context) } } : {},
		initial: config.initial,
		states,
		...config.meta !== void 0 ? { meta: config.meta } : {}
	};
	const finalOutputs = collectTranslatedFinalOutputs(states);
	if (json.output === void 0 && finalOutputs.length === 1) json.output = finalOutputs[0];
	return json;
}
function setupAgentFromConfig(config, options) {
	if (!options || typeof options.compileSchema !== "function") throw new Error("setupAgent.fromConfig(...) requires a 'compileSchema' option: { compileSchema: (jsonSchema, name) => StandardSchemaV1 }. Bring your own JSON Schema engine (Ajv, @cfworker/json-schema, a compiled-Zod-from-JSON-Schema pipeline, ...). Core intentionally ships no JSON Schema engine.");
	const { compileSchema } = options;
	const schemas = createSchemasFromWorkflowConfig(config, compileSchema);
	const requestActors = createRequestActors(createRequestsFromWorkflowConfig(config, compileSchema));
	const actors = createAgentActors(createActorPlaceholdersFromWorkflowConfig(config), requestActors);
	const translation = {
		guards: options.guards ?? {},
		actions: options.actions ?? {},
		syntheticGuards: {},
		transitionTargets: {},
		machineId: config.id
	};
	const json = translateWorkflowConfig(config, translation);
	const machine = machineFromJSON(json, {
		guards: Object.fromEntries(Object.entries({
			...translation.guards,
			...translation.syntheticGuards
		}).map(([name, implementation]) => [name, (args) => Boolean(implementation({
			context: args.context,
			event: args.event
		}))])),
		...options.actions ? { actions: options.actions } : {},
		actors,
		evaluators: { [AGENT_EXPRESSION_LANG]: createWorkflowConfigEvaluator(schemas.context) }
	});
	setAgentExecutionOptions(machine, {
		schemas,
		actors,
		models: {}
	});
	return {
		machine,
		schemas
	};
}
// src/setup-agent.ts
const emptyEventSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		return value !== null && typeof value === "object" && Object.keys(value).length === 0 ? { value: {} } : { issues: [{ message: "Expected an empty event payload" }] };
	},
	jsonSchema: { input: () => ({
		type: "object",
		properties: {},
		additionalProperties: false
	}) }
} };
const USAGE_TOKEN_FIELDS = [
	"inputTokens",
	"outputTokens",
	"totalTokens",
	"reasoningTokens",
	"cachedInputTokens"
];
const USAGE_ATTRIBUTION_FIELDS = [
	"id",
	"src",
	"model",
	"name"
];
const USAGE_KINDS = ["text", "decision"];
const agentUsageEventSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		const issues = [];
		if (!value || typeof value !== "object") return { issues: [{ message: "Expected an '@agent.usage' payload object" }] };
		const event = value;
		const usage = event.usage;
		if (!usage || typeof usage !== "object") issues.push({
			message: "Expected 'usage' to be an object",
			path: ["usage"]
		});
		else for (const field of USAGE_TOKEN_FIELDS) {
			const token = usage[field];
			if (token !== void 0 && (typeof token !== "number" || !Number.isFinite(token))) issues.push({
				message: `Expected a finite number`,
				path: ["usage", field]
			});
		}
		if (event.kind !== void 0 && !USAGE_KINDS.some((kind) => kind === event.kind)) issues.push({
			message: `Expected one of ${USAGE_KINDS.join(", ")}`,
			path: ["kind"]
		});
		for (const field of USAGE_ATTRIBUTION_FIELDS) if (event[field] !== void 0 && typeof event[field] !== "string") issues.push({
			message: "Expected a string",
			path: [field]
		});
		return issues.length > 0 ? { issues } : { value: event };
	}
} };
function withAgentUsageEventSchema(events) {
	const declared = events?.[AGENT_USAGE_EVENT_TYPE];
	if (declared !== void 0 && declared !== agentUsageEventSchema) throw new Error(`setupAgent: event type '${AGENT_USAGE_EVENT_TYPE}' is in the reserved '@agent.' namespace and cannot be declared in 'events' — setupAgent registers it for you with the usage payload schema. Remove it from 'events'; to receive it, declare a transition instead: on: { '${AGENT_USAGE_EVENT_TYPE}': … }.`);
	return {
		...events,
		[AGENT_USAGE_EVENT_TYPE]: agentUsageEventSchema
	};
}
function normalizeEventSchemas(events) {
	return Object.fromEntries(Object.entries(events).map(([type, schema]) => {
		if (schema && typeof schema === "object" && "~standard" in schema) return [type, schema];
		if (!(isPlainObject(schema) && Object.keys(schema).length === 0)) assertStandardSchema(schema, `events.${type}`);
		return [type, emptyEventSchema];
	}));
}
function assertStandardSchema(schema, where) {
	if (schema === void 0 || typeof schema === "object" && schema !== null && "~standard" in schema) return;
	throw new AgentError("invalid-schema", `setupAgent: '${where}' is not a Standard Schema (it has no '~standard' property), so it cannot be used to validate. Use zod 4 or zod 3.24 and later, Valibot, ArkType, or any other Standard Schema library; zod 3.23 and earlier do not implement it.`);
}
function assertStateSchemasAreStandard(states, path = []) {
	for (const [key, state] of Object.entries(states ?? {})) {
		const statePath = [...path, key];
		for (const [name, schema] of Object.entries(state?.schemas ?? {})) assertStandardSchema(schema, `states.${statePath.join(".states.")}.schemas.${name}`);
		assertStateSchemasAreStandard(state?.states, statePath);
	}
}
function createAgentSchemas(schemas) {
	return {
		context: schemas.context,
		events: normalizeEventSchemas(withAgentUsageEventSchema(schemas.events)),
		input: schemas.input,
		output: schemas.output,
		meta: schemas.meta,
		emitted: schemas.emitted
	};
}
function setupAgent(config) {
	const schemas = normalizeAgentSchemas(config);
	for (const key of [
		"context",
		"input",
		"output",
		"meta"
	]) assertStandardSchema(schemas[key], key);
	for (const [type, schema] of Object.entries(schemas.emitted ?? {})) assertStandardSchema(schema, `emitted.${type}`);
	assertStateSchemasAreStandard(config.states);
	const requestActors = createRequestActors(config.requests ?? {});
	const actors = createAgentActors(config.actors, requestActors);
	for (const [name, request] of Object.entries(config.requests ?? {})) {
		const source = request;
		if (source.prompt === void 0 && source.messages === void 0) throw new AgentError("invalid-request", `setupAgent: request '${name}' has neither \`prompt\` nor \`messages\`, so every call to it fails. A request whose executor builds its own model call still needs one: pass the conversation as \`messages: ({ input }) => input.messages\` (or a \`prompt\`) and read it in the executor.`);
		const requestSchemas = request.schemas;
		assertStandardSchema(requestSchemas?.input, `requests.${name}.schemas.input`);
		assertStandardSchema(requestSchemas?.output, `requests.${name}.schemas.output`);
	}
	const setupConfig = {
		schemas: {
			context: schemas.context,
			events: schemas.events,
			input: schemas.input,
			output: schemas.output,
			meta: schemas.meta,
			...schemas.emitted && Object.keys(schemas.emitted).length > 0 ? { emitted: schemas.emitted } : {}
		},
		...config.states ? { states: config.states } : {},
		actors,
		actions: config.actions,
		guards: config.guards,
		delays: config.delays
	};
	const base = setup(setupConfig);
	const createBaseMachine = base.createMachine.bind(base);
	const models = config.models ?? {};
	const machineOptions = {
		schemas,
		actors,
		models
	};
	return Object.assign(base, {
		createMachine(machineConfig) {
			assertStateSchemaKeysExist(config.states, machineConfig?.states);
			const machine = createBaseMachine(withRootOutputFromSingleFinal(machineConfig));
			setAgentExecutionOptions(machine, machineOptions);
			return machine;
		},
		schemas,
		models,
		requests: requestActors
	});
}
function collectFinalStateOutputs(states, outputs = []) {
	for (const state of Object.values(states ?? {})) {
		if (state?.type === "final" && state.output !== void 0) outputs.push(state.output);
		collectFinalStateOutputs(state?.states, outputs);
	}
	return outputs;
}
function withRootOutputFromSingleFinal(config) {
	if (!config || typeof config !== "object" || "output" in config || !("states" in config)) return config;
	const outputs = collectFinalStateOutputs(config.states);
	return outputs.length === 1 ? {
		...config,
		output: outputs[0]
	} : config;
}
(function(_setupAgent) {
	function fromConfig(config, options) {
		return setupAgentFromConfig(config, options);
	}
	_setupAgent.fromConfig = fromConfig;
})(setupAgent || (setupAgent = {}));
function getAgentSchemas(machine) {
	return getAgentExecutionOptions(machine)?.schemas;
}
function createRequestActors(requests) {
	return Object.fromEntries(Object.entries(requests).map(([key, request]) => {
		return [key, createTextLogic({
			...request,
			name: key,
			mode: request.mode ?? "generate"
		})];
	}));
}
function normalizeAgentSchemas(config) {
	if ("schemas" in config && config.schemas) return {
		...config.schemas,
		events: normalizeEventSchemas(withAgentUsageEventSchema(config.schemas.events))
	};
	const loose = config;
	return createAgentSchemas({
		...loose,
		context: loose.context
	});
}
function assertStateSchemaKeysExist(stateSchemas, machineStates, path = []) {
	if (!stateSchemas) return;
	for (const [key, stateSchema] of Object.entries(stateSchemas)) {
		const machineState = machineStates?.[key];
		if (!machineState || typeof machineState !== "object") {
			const validKeys = Object.keys(machineStates ?? {});
			const parent = path.length > 0 ? ` of state '${path.join(".")}'` : "";
			throw new Error(`setupAgent: 'states' key '${[...path, key].join(".")}' does not name a state in the machine config, so its state schema would silently never apply. Valid child states${parent}: ${validKeys.join(", ") || "(none)"}. Fix the key to match a state in createMachine({ states }), or remove it from setupAgent({ states }).`);
		}
		if (stateSchema && typeof stateSchema === "object" && "states" in stateSchema && stateSchema.states) assertStateSchemaKeysExist(stateSchema.states, machineState.states, [...path, key]);
	}
}
const RESERVED_AGENT_ACTOR_KEYS = [
	...Object.keys(builtinTextActors),
	DECIDE_ACTOR,
	ACT_ACTOR
];
const RESERVED_AGENT_KEY_PREFIX = "agent.";
function assertActorKeys(actors, requests) {
	const seenIn = /* @__PURE__ */ new Map();
	const groups = [["actors", actors], ["requests", requests]];
	for (const [groupName, group] of groups) for (const key of Object.keys(group ?? {})) {
		if (RESERVED_AGENT_ACTOR_KEYS.some((reserved) => reserved === key)) throw new Error(`setupAgent: '${groupName}' key '${key}' is a reserved builtin agent actor and cannot be redefined here (it would silently clobber the builtin). Reserved keys: ${RESERVED_AGENT_ACTOR_KEYS.join(", ")}. To deliberately override a builtin, do it on the created machine instead: machine.provide({ actors: { '${key}': ... } }).`);
		if (key.startsWith(RESERVED_AGENT_KEY_PREFIX)) throw new Error(`setupAgent: '${groupName}' key '${key}' uses the reserved '${RESERVED_AGENT_KEY_PREFIX}' namespace, which belongs to the library (${RESERVED_AGENT_ACTOR_KEYS.join(", ")}, and anything added later). Rename it without the '${RESERVED_AGENT_KEY_PREFIX}' prefix.`);
		const existingGroup = seenIn.get(key);
		if (existingGroup) throw new Error(`setupAgent: key '${key}' is defined in both '${existingGroup}' and '${groupName}'. Each actor source key must be unique across 'actors' and 'requests'.`);
		seenIn.set(key, groupName);
	}
}
function createAgentActors(actors, requestActors) {
	assertActorKeys(actors, requestActors);
	return {
		...builtinTextActors,
		[DECIDE_ACTOR]: createDecideActor(),
		[ACT_ACTOR]: createActActor(),
		...actors,
		...requestActors
	};
}
export { setupAgentFromConfig as i, getAgentSchemas as n, setupAgent as r, createAgentSchemas as t };
