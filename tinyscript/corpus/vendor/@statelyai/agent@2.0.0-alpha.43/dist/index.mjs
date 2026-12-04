import { $ as getMessageText, B as providerOutputSchema, F as getCallUsage, I as isTextLogic, M as getAgentOutputMode, N as getCallFinishReason, Q as getJsonSchemaSync, R as parseOutput, S as AGENT_USAGE_EVENT_TYPE, U as executorBoundLogics, W as getAgentExecutionOptions, Y as assistantMessage, Z as getJsonSchema, at as toolMessage, et as getStateMeta, ft as AgentError, it as systemMessage, j as createTextLogic, k as bindRequestExecutor, nt as isStandardSchema, ot as userMessage, pt as AgentTruncatedError, r as AgentMachineVersionMismatchError, tt as getStatePath, z as parseProviderOutput } from "./event-log-DVFZtFQo.mjs";
import { n as getAgentSchemas, r as setupAgent, t as createAgentSchemas } from "./setup-agent-C1t8_kHL.mjs";
import { a as createDecisionRequest, c as renderDecisionAttempts, d as AgentInvalidEventPayloadError, f as getAcceptedEvents, i as createDecisionLogic, s as isDecisionLogic, t as AgentDecisionExhaustedError, u as resolveDecision, v as parseAgentEvent } from "./decision-CqtqNaS8.mjs";
import { i as isActLogic, n as DEFAULT_ACT_MAX_STEPS, t as ACT_STATE_EXITED } from "./act-CnlYWEfA.mjs";
import { _ as serializeTraceEvent, a as AgentSnapshotInvalidError, b as decideNext, c as bindDecisionForProvide, d as createAgentRuntime, f as getConfiguredInvokeSrcs, h as runAgent, i as AgentSnapshotDivergedError, l as bindTextForProvide, m as isStateMachineLogic, n as mapEffects, o as bindActForProvide, p as isAgentIdle, r as AgentMaxModelCallsExceededError, s as bindChildMachineForProvide, t as isAsyncIterable, u as createAgentInbox, v as toJsonValue, y as traceTransitions } from "./effects-Y8ExXIud.mjs";
import { createAsyncLogic, machineToJSON } from "xstate";
import { parse } from "acorn";
import { t as AgentEventLogConflictError } from "./event-log-store-DczHtpiB.mjs";
// src/messages.ts
const KNOWN_PART_TYPES = /* @__PURE__ */ new Set([
	"text",
	"image",
	"file",
	"tool-call",
	"tool-result"
]);
const USER_PART_TYPES = /* @__PURE__ */ new Set([
	"text",
	"image",
	"file"
]);
const ASSISTANT_PART_TYPES = /* @__PURE__ */ new Set([
	"text",
	"file",
	"tool-call",
	"tool-result"
]);
const TOOL_PART_TYPES = /* @__PURE__ */ new Set(["tool-result"]);
const TOOL_RESULT_CONTENT_PART_TYPES = /* @__PURE__ */ new Set(["text", "image"]);
function isKnownPart(part) {
	const type = part && typeof part === "object" ? part.type : void 0;
	return typeof type === "string" && KNOWN_PART_TYPES.has(type);
}
function requireString(part, type, field) {
	return typeof part[field] === "string" ? void 0 : `${type} part requires a string "${field}"`;
}
function isMediaData(value) {
	return typeof value === "string" || value instanceof Uint8Array || value instanceof ArrayBuffer || value instanceof URL;
}
function requireMediaData(part, type, field) {
	return isMediaData(part[field]) ? void 0 : `${type} part requires "${field}" to be a string, Uint8Array, ArrayBuffer, or URL`;
}
const TOOL_RESULT_OUTPUT_TYPES = /* @__PURE__ */ new Set([
	"text",
	"json",
	"error-text",
	"error-json",
	"content"
]);
function validateToolResultOutput(output) {
	if (!output || typeof output !== "object" || Array.isArray(output)) return "tool-result part requires an \"output\" object";
	const record = output;
	const outputType = record.type;
	if (typeof outputType !== "string" || !TOOL_RESULT_OUTPUT_TYPES.has(outputType)) return `Unknown tool-result output type: ${JSON.stringify(outputType)}`;
	if (outputType === "text" || outputType === "error-text") {
		if (typeof record.value !== "string") return `tool-result output of type "${outputType}" requires a string "value"`;
		return;
	}
	if (outputType === "content") {
		if (!Array.isArray(record.value)) return "tool-result output of type \"content\" requires an array \"value\"";
		for (const contentPart of record.value) {
			const error = validatePart(contentPart, TOOL_RESULT_CONTENT_PART_TYPES, "tool-result output content");
			if (error) return error;
		}
		return;
	}
	return record.value !== void 0 ? void 0 : `tool-result output of type "${outputType}" requires a "value"`;
}
function validatePart(part, allowedTypes, location) {
	if (!isKnownPart(part)) {
		const type = part && typeof part === "object" ? part.type : void 0;
		return `Unknown message part type: ${JSON.stringify(type)}`;
	}
	if (!allowedTypes.has(part.type)) return `${location} does not allow "${part.type}" parts`;
	const record = part;
	switch (record.type) {
		case "text": return requireString(record, "text", "text");
		case "image": return requireMediaData(record, "image", "image");
		case "file": return requireMediaData(record, "file", "data") ?? requireString(record, "file", "mediaType");
		case "tool-call": return requireString(record, "tool-call", "toolCallId") ?? requireString(record, "tool-call", "toolName") ?? ("input" in record ? void 0 : "tool-call part requires an \"input\" value");
		case "tool-result": return requireString(record, "tool-result", "toolCallId") ?? requireString(record, "tool-result", "toolName") ?? validateToolResultOutput(record.output);
		default: return;
	}
}
function validatePartsArray(content, allowedTypes, location) {
	if (!Array.isArray(content)) return "Expected content to be a string or an array of parts";
	for (const part of content) {
		const error = validatePart(part, allowedTypes, location);
		if (error) return error;
	}
}
const messagesSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		if (!Array.isArray(value)) return { issues: [{ message: "Expected an array of agent messages" }] };
		for (const message of value) {
			if (!message || typeof message !== "object") return { issues: [{ message: "Expected an array of agent messages" }] };
			const role = message.role;
			const content = message.content;
			if (role !== "system" && role !== "user" && role !== "assistant" && role !== "tool") return { issues: [{ message: `Unknown message role: ${JSON.stringify(role)}` }] };
			if (role === "system") {
				if (typeof content !== "string") return { issues: [{ message: "system message content must be a string" }] };
				continue;
			}
			if (role === "tool") {
				const error = validatePartsArray(content, TOOL_PART_TYPES, "tool message content");
				if (error) return { issues: [{ message: error }] };
				continue;
			}
			if (typeof content === "string") continue;
			const error = validatePartsArray(content, role === "user" ? USER_PART_TYPES : ASSISTANT_PART_TYPES, `${role} message content`);
			if (error) return { issues: [{ message: error }] };
		}
		return { value };
	}
} };
function isAgentMessages(value) {
	const result = messagesSchema["~standard"].validate(value);
	return !(result instanceof Promise) && !("issues" in result && result.issues);
}
// src/interaction.ts
function issue(message, path) {
	return {
		message,
		path
	};
}
function validateEventMeta(value, path) {
	if (typeof value === "string") return [];
	if (!value || typeof value !== "object" || Array.isArray(value)) return [issue("Expected a label string or an interaction event descriptor", path)];
	const descriptor = value;
	const issues = [];
	if (descriptor["label"] !== void 0 && typeof descriptor["label"] !== "string") issues.push(issue("Expected a string", [...path, "label"]));
	if (descriptor["style"] !== void 0 && typeof descriptor["style"] !== "string") issues.push(issue("Expected a string", [...path, "style"]));
	const event = descriptor["event"];
	if (event !== void 0 && (!event || typeof event !== "object" || Array.isArray(event))) issues.push(issue("Expected an object of fixed event fields", [...path, "event"]));
	return issues;
}
function validateChoice(value, path) {
	if (!value || typeof value !== "object" || Array.isArray(value)) return [issue("Expected a { label, event } choice", path)];
	const choice = value;
	const issues = [];
	if (typeof choice["label"] !== "string") issues.push(issue("Expected a string", [...path, "label"]));
	if (choice["style"] !== void 0 && typeof choice["style"] !== "string") issues.push(issue("Expected a string", [...path, "style"]));
	const event = choice["event"];
	if (!event || typeof event !== "object" || Array.isArray(event) || typeof event.type !== "string") issues.push(issue("Expected an event object with a string `type`", [...path, "event"]));
	return issues;
}
const interactionMetaSchema = { "~standard": {
	version: 1,
	vendor: "statelyai-agent",
	validate(value) {
		if (!value || typeof value !== "object" || Array.isArray(value)) return { issues: [{ message: "Expected a state meta object" }] };
		const actor = value["actor"];
		if (actor !== void 0 && actor !== "human") return { issues: [issue("Expected \"human\"", ["actor"])] };
		const interaction = value["interaction"];
		if (interaction === void 0) return { value };
		if (!interaction || typeof interaction !== "object" || Array.isArray(interaction)) return { issues: [issue("Expected an interaction descriptor object", ["interaction"])] };
		const descriptor = interaction;
		const issues = [];
		const label = descriptor["label"];
		if (label !== void 0 && typeof label !== "string" && typeof label !== "function") issues.push(issue("Expected a string or a (context) => string", ["interaction", "label"]));
		const events = descriptor["events"];
		if (events !== void 0) {
			if (!events || typeof events !== "object" || Array.isArray(events)) issues.push(issue("Expected an object keyed by event type", ["interaction", "events"]));
			else for (const [type, config] of Object.entries(events)) issues.push(...validateEventMeta(config, [
				"interaction",
				"events",
				type
			]));
		}
		const choices = descriptor["choices"];
		if (choices !== void 0 && typeof choices !== "string") {
			if (!Array.isArray(choices)) issues.push(issue("Expected an array of choices or a context path string", ["interaction", "choices"]));
			else choices.forEach((choice, index) => {
				issues.push(...validateChoice(choice, [
					"interaction",
					"choices",
					index
				]));
			});
		}
		const textEvent = descriptor["textEvent"];
		if (textEvent !== void 0 && typeof textEvent !== "string" && !(textEvent && typeof textEvent === "object" && typeof textEvent.type === "string" && typeof textEvent.field === "string")) issues.push(issue("Expected a string or { type, field }", ["interaction", "textEvent"]));
		return issues.length > 0 ? { issues } : { value };
	}
} };
function readPath(value, path) {
	return path.split(".").reduce((current, key) => {
		if (!current || typeof current !== "object") return void 0;
		return current[key];
	}, value);
}
function interpolate(label, context, preserveWhitespace) {
	return collapseWhitespace(label.replace(/\{([^{}]+)\}/g, (_, path) => {
		const value = readPath(context, path.trim());
		return value === void 0 || value === null ? "" : String(value);
	}), preserveWhitespace);
}
function collapseWhitespace(text, preserveWhitespace) {
	return preserveWhitespace ? text : text.replace(/\s+/g, " ").trim();
}
function eventSchemasOf(snapshot) {
	const machine = snapshot.machine;
	return getAgentExecutionOptions(machine)?.schemas?.events ?? (machine?.schemas)?.events;
}
function isChoice(value) {
	return validateChoice(value, []).length === 0;
}
function getInteraction(snapshot, options = {}) {
	const interaction = getStateMeta(snapshot).interaction;
	if (!interaction) return void 0;
	const preserveWhitespace = options.preserveWhitespace ?? false;
	const eventSchemas = eventSchemasOf(snapshot);
	const accepted = new Set(getAcceptedEvents(snapshot).map((event) => event.type));
	const label = typeof interaction.label === "function" ? collapseWhitespace(interaction.label({ context: snapshot.context }), preserveWhitespace) : interpolate(interaction.label ?? "", snapshot.context, preserveWhitespace);
	const events = Object.entries(interaction.events ?? {}).filter((entry) => entry[1] !== void 0 && accepted.has(entry[0])).map(([type, config]) => {
		return [type, typeof config === "string" ? { label: config } : config];
	}).filter(([type, descriptor]) => {
		try {
			const complete = parseAgentEvent(snapshot, {
				...descriptor.event,
				type
			}, { events: eventSchemas });
			return snapshot.can(complete);
		} catch {
			return true;
		}
	}).map(([type, descriptor]) => {
		return {
			type,
			label: interpolate(descriptor.label ?? type, snapshot.context, preserveWhitespace),
			...descriptor.style ? { style: descriptor.style } : {},
			...descriptor.event ? { event: descriptor.event } : {}
		};
	});
	const declaresChoices = interaction.choices !== void 0;
	const declared = typeof interaction.choices === "string" ? readPath(snapshot.context, interaction.choices) : interaction.choices;
	const choices = (Array.isArray(declared) ? declared : []).filter(isChoice).filter((choice) => {
		try {
			const event = parseAgentEvent(snapshot, choice.event, { events: eventSchemas });
			return snapshot.can(event);
		} catch {
			return false;
		}
	}).map((choice) => ({
		label: interpolate(choice.label, snapshot.context, preserveWhitespace),
		event: choice.event,
		...choice.style ? { style: choice.style } : {}
	}));
	const text = typeof interaction.textEvent === "string" ? {
		type: interaction.textEvent,
		field: "text"
	} : interaction.textEvent;
	return {
		label,
		events,
		...declaresChoices ? { choices } : {},
		...text && accepted.has(text.type) ? {
			textEvent: text.type,
			...text.field !== "text" ? { textField: text.field } : {}
		} : {}
	};
}
function eventFromInteraction(snapshot, choice) {
	const interaction = getInteraction(snapshot);
	if (!interaction) throw new AgentInvalidEventPayloadError("(interaction)", "this state renders no interaction, so there is no choice to convert.");
	let event;
	if (!("type" in choice) && "choice" in choice) {
		const choices = interaction.choices ?? [];
		const key = choice.choice;
		const labeled = typeof key === "number" ? [] : choices.flatMap((candidate, index) => candidate.label === key ? [index] : []);
		if (labeled.length > 1) throw new AgentInvalidEventPayloadError("(choice)", `${labeled.length} choices are labeled ${JSON.stringify(key)} (indexes ${labeled.join(", ")}); pass { choice: <index> } to pick one.`);
		const picked = typeof key === "number" ? choices[key] : choices[labeled[0] ?? -1];
		if (!picked) throw new AgentInvalidEventPayloadError("(choice)", `this interaction offers no choice ${JSON.stringify(key)}. Choices: ${choices.map(({ label }) => JSON.stringify(label)).join(", ") || "(none)"}.`);
		event = { ...picked.event };
	} else if ("text" in choice) {
		if (!interaction.textEvent) throw new AgentInvalidEventPayloadError("(text)", `this interaction takes no free text. Choices: ${interaction.events.map(({ type }) => type).join(", ") || "(none)"}.`);
		event = {
			type: interaction.textEvent,
			[interaction.textField ?? "text"]: choice.text
		};
	} else {
		const descriptor = interaction.events.find(({ type }) => type === choice.type);
		if (!descriptor) throw new AgentInvalidEventPayloadError(choice.type, `this interaction does not offer that choice. Choices: ${interaction.events.map(({ type }) => type).join(", ") || "(none)"}.`);
		event = {
			...choice,
			...descriptor.event,
			type: choice.type
		};
	}
	return parseAgentEvent(snapshot, event, { events: eventSchemasOf(snapshot) });
}
// src/internal/transition-source.ts
const isNode = (value) => typeof value === "object" && value !== null && typeof value.type === "string";
const FUNCTION_TYPES = /* @__PURE__ */ new Set([
	"ArrowFunctionExpression",
	"FunctionExpression",
	"FunctionDeclaration"
]);
function parseFunction(code) {
	for (const text of [`(${code})`, `({${code}})`]) {
		let program;
		try {
			program = parse(text, { ecmaVersion: "latest" });
		} catch {
			continue;
		}
		let expression = program.body?.[0]?.expression;
		if (expression?.type === "ObjectExpression") expression = expression.properties?.[0]?.value;
		if (expression && FUNCTION_TYPES.has(expression.type)) return {
			fn: expression,
			text
		};
	}
}
function walk(node, visit, deep = false) {
	for (const [key, value] of Object.entries(node)) {
		if (key === "start" || key === "end") continue;
		for (const child of Array.isArray(value) ? value : [value]) {
			if (!isNode(child)) continue;
			visit(child);
			if (deep || !FUNCTION_TYPES.has(child.type)) walk(child, visit, deep);
		}
	}
}
const DECLINE = Symbol("decline");
const UNKNOWN = Symbol("unknown");
function scopeOf(fn, text) {
	const declared = /* @__PURE__ */ new Map();
	const assigned = /* @__PURE__ */ new Set();
	walk(fn.body, (node) => {
		if (node.type === "VariableDeclarator" && node.id.type === "Identifier") declared.set(node.id.name, declared.has(node.id.name) ? null : node.init ?? null);
	});
	walk(fn.body, (node) => {
		if (node.type === "AssignmentExpression") {
			const name = rootName(node.left);
			if (name) assigned.add(name);
		} else if (node.type === "UpdateExpression") {
			const name = rootName(node.argument);
			if (name) assigned.add(name);
		} else if (node.type === "UnaryExpression" && node.operator === "delete") {
			const name = rootName(node.argument);
			if (name) assigned.add(name);
		} else if (node.type === "CallExpression") {
			for (const argument of node.arguments) if (argument.type === "Identifier") assigned.add(argument.name);
			const name = node.callee.type === "MemberExpression" ? rootName(node.callee.object) : void 0;
			if (name) assigned.add(name);
		}
	}, true);
	const constants = /* @__PURE__ */ new Map();
	for (const [name, init] of declared) if (init && !assigned.has(name)) constants.set(name, init);
	const kept = /* @__PURE__ */ new Set(["context"]);
	const param = fn.params?.[0];
	const binding = param?.type === "AssignmentPattern" ? param.left : param;
	if (binding?.type === "Identifier") kept.add(`${binding.name}.context`);
	if (binding?.type === "ObjectPattern") for (const property of binding.properties) {
		if (property.type !== "Property" || keyName(property) !== "context") continue;
		const value = property.value.type === "AssignmentPattern" ? property.value.left : property.value;
		if (value.type === "Identifier") kept.add(value.name);
	}
	return {
		text,
		constants,
		kept
	};
}
function rootName(node) {
	let current = node;
	while (current.type === "MemberExpression") current = current.object;
	return current.type === "Identifier" ? current.name : void 0;
}
const keyName = (property) => property.computed ? void 0 : property.key.type === "Identifier" ? property.key.name : typeof property.key.value === "string" ? property.key.value : void 0;
const sourceOf = (scope, node) => scope.text.slice(node.start, node.end).replace(/\s+/g, " ");
function values(node, scope, depth = 0) {
	if (depth > 20) return [UNKNOWN];
	switch (node.type) {
		case "ConditionalExpression": return [...values(node.consequent, scope, depth + 1), ...values(node.alternate, scope, depth + 1)];
		case "LogicalExpression": return node.operator === "&&" ? [DECLINE, ...values(node.right, scope, depth + 1)] : [...values(node.left, scope, depth + 1), ...values(node.right, scope, depth + 1)];
		case "SequenceExpression": return values(node.expressions.at(-1), scope, depth + 1);
		case "Literal": return node.value === null ? [DECLINE] : [node];
		case "UnaryExpression": return node.operator === "void" ? [DECLINE] : [UNKNOWN];
		case "Identifier": {
			if (node.name === "undefined") return [DECLINE];
			const init = scope.constants.get(node.name);
			return init ? values(init, scope, depth + 1) : [UNKNOWN];
		}
		case "ObjectExpression":
		case "TemplateLiteral": return [node];
		default: return [UNKNOWN];
	}
}
function returnedValues(fn, scope) {
	if (fn.body.type !== "BlockStatement") return values(fn.body, scope);
	const returned = [];
	walk(fn.body, (node) => {
		if (node.type !== "ReturnStatement") return;
		if (node.argument) returned.push(...values(node.argument, scope));
		else returned.push(DECLINE);
	});
	if (completes(fn.body)) returned.push(DECLINE);
	return returned;
}
function completes(node) {
	if (!node) return true;
	switch (node.type) {
		case "ReturnStatement":
		case "ThrowStatement": return false;
		case "BlockStatement": return node.body.every(completes);
		case "IfStatement": return !node.alternate || completes(node.consequent) || completes(node.alternate);
		case "TryStatement":
			if (node.finalizer && !completes(node.finalizer)) return false;
			return completes(node.block) || (node.handler ? completes(node.handler.body) : false);
		case "SwitchStatement":
			if (!node.cases.some((c) => c.test === null)) return true;
			if (breaksOut(node)) return true;
			return (node.cases.at(-1)?.consequent ?? []).every(completes);
		default: return true;
	}
}
function breaksOut(node) {
	let found = false;
	const visit = (child) => {
		if (found || FUNCTION_TYPES.has(child.type)) return;
		if (child.type === "BreakStatement" && !child.label) {
			found = true;
			return;
		}
		if (/^(For|ForIn|ForOf|While|DoWhile|Switch)Statement$/.test(child.type)) return;
		for (const [key, value] of Object.entries(child)) {
			if (key === "start" || key === "end") continue;
			for (const item of Array.isArray(value) ? value : [value]) if (isNode(item)) visit(item);
		}
	};
	for (const c of node.cases) for (const statement of c.consequent) visit(statement);
	return found;
}
function literalString(node) {
	if (node.type === "Literal" && typeof node.value === "string") return node.value;
	if (node.type === "TemplateLiteral" && node.expressions.length === 0) return node.quasis[0]?.value.cooked ?? void 0;
}
function objectKeys(node, scope, keys, depth = 0) {
	for (const value of values(node, scope, depth)) {
		if (value === DECLINE) continue;
		if (value === UNKNOWN || value.type !== "ObjectExpression") {
			const text = value === UNKNOWN ? sourceOf(scope, node) : sourceOf(scope, value);
			if (!scope.kept.has(text)) keys.add(`…${text}`);
			continue;
		}
		for (const property of value.properties) {
			if (property.type === "SpreadElement") {
				const text = sourceOf(scope, property.argument);
				if (!scope.kept.has(text)) keys.add(`…${text}`);
				continue;
			}
			keys.add(keyName(property) ?? `[${sourceOf(scope, property.key)}]`);
		}
	}
}
function targetOf$1(object, scope, depth = 0) {
	let target;
	for (const property of object.properties) {
		if (property.type === "Property") {
			if (keyName(property) === "target") target = property.value;
			continue;
		}
		const spread = depth < 20 ? values(property.argument, scope, depth + 1) : [UNKNOWN];
		if (spread.length !== 1) {
			target = UNKNOWN;
			continue;
		}
		const only = spread[0];
		if (only === DECLINE) continue;
		if (only === UNKNOWN || only.type !== "ObjectExpression") target = UNKNOWN;
		else target = targetOf$1(only, scope, depth + 1) ?? target;
	}
	return target;
}
function readTransitionSource(code) {
	const parsed = parseFunction(code);
	if (!parsed) return void 0;
	const scope = scopeOf(parsed.fn, parsed.text);
	const result = {
		targets: [],
		unknown: false,
		stays: false,
		declines: false,
		context: []
	};
	const targets = /* @__PURE__ */ new Set();
	const context = /* @__PURE__ */ new Set();
	for (const value of returnedValues(parsed.fn, scope)) {
		if (value === DECLINE) {
			result.declines = true;
			continue;
		}
		if (value === UNKNOWN || value.type !== "ObjectExpression") {
			result.unknown = true;
			continue;
		}
		const target = targetOf$1(value, scope);
		if (target === void 0) result.stays = true;
		else if (target === UNKNOWN) result.unknown = true;
		else for (const option of values(target, scope)) {
			const literal = option === DECLINE || option === UNKNOWN ? void 0 : literalString(option);
			if (literal !== void 0) targets.add(literal);
			else if (option === DECLINE) result.stays = true;
			else result.unknown = true;
		}
		const patch = value.properties.find((property) => property.type === "Property" && keyName(property) === "context");
		if (patch) objectKeys(patch.value, scope, context);
	}
	result.targets = [...targets];
	result.context = [...context];
	return result;
}
function readContextSource(code) {
	const parsed = parseFunction(code);
	if (!parsed) return void 0;
	const scope = scopeOf(parsed.fn, parsed.text);
	const keys = /* @__PURE__ */ new Set();
	for (const value of returnedValues(parsed.fn, scope)) {
		if (value === DECLINE) continue;
		if (value === UNKNOWN) keys.add("…");
		else objectKeys(value, scope, keys);
	}
	return [...keys];
}
// src/describe-machine.ts
const isObject = (value) => typeof value === "object" && value !== null && !Array.isArray(value);
const toList = (value) => value === void 0 ? [] : Array.isArray(value) ? value : [value];
const oneLine = (text) => text.replace(/\s+/g, " ").trim();
function codeOf(value) {
	const code = typeof value === "function" ? String(value) : isObject(value) && typeof value["@code"] === "string" ? value["@code"] : void 0;
	return code === void 0 ? void 0 : unbundle(code);
}
function unbundle(code) {
	return code.replace(/\(0,\s*__vite_ssr_import_\d+__\.(?!default\b)([\w$]+)\)/g, "$1").replace(/__vite_ssr_import_\d+__\.(?!default\b)/g, "");
}
function decodeExpr(value) {
	if (isObject(value) && typeof value["@expr"] === "string") try {
		return JSON.parse(value["@expr"]);
	} catch {
		return value["@expr"];
	}
	return value;
}
function resolveTarget(source, target) {
	if (target.startsWith("#")) try {
		return source.machine.getStateNodeById(target.slice(1));
	} catch {
		return;
	}
	const [from, path] = target.startsWith(".") ? [source, target.slice(1)] : [source.parent ?? source, target];
	let node = from;
	for (const key of path.split(".")) node = node?.states[key];
	return node;
}
const nameOf = (source, target) => target.parent === source.parent ? target.key : target.path.join(".");
function contextKeys(transition, code) {
	const keys = /* @__PURE__ */ new Set();
	if (code) for (const key of readTransitionSource(code)?.context ?? []) keys.add(key);
	if (transition) {
		const context = decodeExpr(transition.context);
		const contextCode = codeOf(context);
		if (contextCode) for (const key of readContextSource(contextCode) ?? ["…"]) keys.add(key);
		else if (isObject(context)) for (const key of Object.keys(context)) keys.add(key);
		for (const action of toList(transition.actions)) if (isObject(action) && action.type === "@xstate.assign") {
			const assigned = decodeExpr(action.context);
			if (isObject(assigned)) for (const key of Object.keys(assigned)) keys.add(key);
		}
	}
	return [...keys];
}
function guardText(guard) {
	if (guard === void 0 || guard === null) return void 0;
	const decoded = decodeExpr(guard);
	if (typeof decoded === "string") return oneLine(/^\{\{\s*([\s\S]*?)\s*\}\}$/.exec(decoded)?.[1] ?? decoded);
	if (isObject(decoded) && typeof decoded.type === "string") return decoded.type.startsWith("__fromConfigGuard") ? "guarded" : decoded.type;
	return "guarded";
}
const targetOf = (source, target) => {
	const node = resolveTarget(source, target);
	return node ? {
		name: nameOf(source, node),
		node
	} : { name: `${target} ?` };
};
function readTransition(source, head, label, transition, options = {}) {
	const choice = options.choice ?? false;
	const info = {
		head,
		label,
		choice,
		transition,
		targets: [],
		unknown: false,
		conditional: false,
		human: false,
		sets: []
	};
	const code = codeOf(transition);
	if (typeof transition === "string") info.targets = [targetOf(source, transition)];
	else if (code !== void 0) {
		const read = readTransitionSource(code);
		if (!read) info.unknown = true;
		else {
			const unique = /* @__PURE__ */ new Map();
			for (const target of read.targets.map((t) => targetOf(source, t))) {
				const key = target.node ?? target.name;
				if (!unique.has(key)) unique.set(key, target);
			}
			info.targets = [...unique.values()];
			info.unknown = read.unknown;
			info.conditional = info.targets.length + (read.unknown ? 1 : 0) > 1 || !choice && (read.declines || read.stays);
		}
		info.sets = contextKeys(void 0, code);
	} else if (isObject(transition) && !("@expr" in transition)) {
		info.targets = toList(transition.target).filter((t) => typeof t === "string").map((target) => targetOf(source, target));
		info.guard = guardText(transition[options.guardKey ?? "guard"]);
		info.description = typeof transition.description === "string" ? transition.description : void 0;
		info.human = isObject(transition.meta) && transition.meta.actor === "human";
		info.sets = contextKeys(transition, void 0);
	} else info.unknown = true;
	return info;
}
function targetText(info) {
	const parts = [...new Set(info.targets.map((target) => target.name))];
	if (info.unknown) parts.push("?");
	if (!parts.length) return "(stays)";
	if (parts.length === 1 && info.unknown) return "?";
	return `${parts.join(", ")}${info.conditional ? " (conditional)" : ""}`;
}
function transitionLine(info) {
	const { head, human, guard, sets, description } = info;
	return `${head}${human ? " (human)" : ""}${guard ? ` if ${guard}` : ""} → ${targetText(info)}${sets.length ? `; sets ${sets.join(", ")}` : ""}${description ? ` - ${oneLine(description)}` : ""}`;
}
function formatMs(ms) {
	if (ms < 1e3) return `${ms}ms`;
	return `${ms / 1e3}s`;
}
function delayText(key, delays) {
	if (/^\d+(\.\d+)?$/.test(key)) return formatMs(Number(key));
	const delay = delays[key];
	return typeof delay === "number" ? `${key} (${formatMs(delay)})` : key;
}
function sourceLines(transition, pad) {
	const code = codeOf(transition) ?? (isObject(transition) ? codeOf(decodeExpr(transition.context)) : void 0);
	if (!code) return [];
	const [first = "", ...rest] = code.split("\n");
	const indent = Math.min(...rest.filter((line) => line.trim()).map((line) => /^\s*/.exec(line)[0].length));
	return [first, ...rest.map((line) => line.slice(Number.isFinite(indent) ? indent : 0))].filter((line) => line.trim()).map((line) => `${pad}  | ${line.trimEnd()}`);
}
function readTransitions(node, json, delays) {
	const entries = [];
	const push = (head, label, value) => {
		for (const transition of toList(value)) entries.push(readTransition(node, head, label, transition));
	};
	for (const [event, value] of Object.entries(isObject(json.on) ? json.on : {})) if (event === "xstate.done.state") push("onDone", "onDone", value);
	else push(`on ${event}`, event, value);
	push("onDone", "onDone", json.onDone);
	push("always", "always", json.always);
	for (const [key, value] of Object.entries(isObject(json.after) ? json.after : {})) {
		const after = `after ${delayText(key, delays)}`;
		push(after, after, value);
	}
	for (const invoke of toList(json.invoke)) {
		if (!isObject(invoke)) continue;
		const src = typeof invoke.src === "string" ? invoke.src : "(inline)";
		const id = typeof invoke.id === "string" && invoke.id !== src ? ` (${invoke.id})` : "";
		const name = typeof invoke.id === "string" ? invoke.id : src;
		entries.push({ invoke: `invoke ${src}${id}` });
		push("  done", `${name} done`, invoke.onDone);
		push("  error", `${name} error`, invoke.onError);
	}
	if (json.choice !== void 0) toList(json.choice).forEach((branch, index) => {
		const head = isObject(branch) && branch.when !== void 0 || index === 0 ? "choice" : "choice else";
		entries.push(readTransition(node, head, head === "choice" ? "" : "else", branch, {
			guardKey: "when",
			choice: true
		}));
	});
	return entries;
}
function transitionLines(node, json, delays, pad, source) {
	const lines = [];
	if (source) for (const key of ["entry", "exit"]) for (const action of toList(json[key])) {
		const code = sourceLines(action, pad);
		if (code.length) lines.push(`${pad}${key}`, ...code);
	}
	for (const entry of readTransitions(node, json, delays)) {
		if ("invoke" in entry) {
			lines.push(`${pad}${entry.invoke}`);
			continue;
		}
		lines.push(`${pad}${transitionLine(entry)}`);
		if (source) lines.push(...sourceLines(entry.transition, pad));
	}
	return lines;
}
function stateLine(node, json) {
	let marker = "";
	if (node.type === "final" || node.type === "choice" || node.type === "parallel") marker = ` (${node.type})`;
	else if (node.type === "history") marker = json.history === "deep" ? " (history, deep)" : " (history)";
	else if (node.type === "compound" && typeof json.initial === "string") marker = ` (initial: ${json.initial})`;
	const tags = node.tags.length ? ` [tags: ${node.tags.join(", ")}]` : "";
	const interaction = node.meta?.interaction;
	const label = !interaction ? "" : typeof interaction.label === "string" ? ` [interaction: "${oneLine(interaction.label)}"]` : typeof interaction.label === "function" ? " [interaction: computed label]" : " [interaction]";
	const description = node.description ? ` - ${oneLine(node.description)}` : "";
	return `${node.key}${marker}${tags}${label}${description}`;
}
function eventLines(machine) {
	const schemas = getAgentExecutionOptions(machine)?.schemas?.events ?? machine.schemas?.events ?? {};
	const lines = [];
	for (const type of Object.keys(schemas).sort()) {
		if (type.startsWith("@agent.") || type.startsWith("xstate.")) continue;
		let schema;
		try {
			schema = getJsonSchemaSync(schemas[type]);
		} catch {
			schema = void 0;
		}
		const direct = schemas[type].description;
		const description = typeof schema?.description === "string" ? schema.description : typeof direct === "string" ? direct : void 0;
		lines.push(`  ${type}${description ? ` - ${oneLine(description)}` : ""}`);
		const properties = isObject(schema?.properties) ? schema.properties : {};
		const required = new Set(Array.isArray(schema?.required) ? schema.required : []);
		for (const [field, property] of Object.entries(properties)) {
			if (!isObject(property)) continue;
			const fieldType = Array.isArray(property.enum) ? property.enum.map((value) => JSON.stringify(value)).join(" | ") : Array.isArray(property.type) ? property.type.join(" | ") : typeof property.type === "string" ? property.type : void 0;
			const fieldDescription = typeof property.description === "string" ? ` - ${oneLine(property.description)}` : "";
			lines.push(`    ${field}${required.has(field) ? "" : "?"}${fieldType ? `: ${fieldType}` : ""}${fieldDescription}`);
		}
	}
	return lines;
}
const MERMAID_RESERVED = /* @__PURE__ */ new Set([
	"as",
	"class",
	"classdef",
	"click",
	"default",
	"direction",
	"end",
	"hide",
	"href",
	"note",
	"scale",
	"state",
	"statediagram",
	"style"
]);
const MERMAID_ENTITIES = {
	"#": "#35;",
	":": "#58;",
	";": "#59;",
	"\"": "#quot;",
	"<": "#lt;",
	">": "#gt;"
};
const mermaidText = (text) => oneLine(text).replace(/[#:;"<>]/g, (char) => MERMAID_ENTITIES[char]);
function edgeLabel(info) {
	const label = `${info.label}${info.conditional && !info.choice ? "?" : ""}`;
	return info.guard ? `${label}${label ? " " : ""}[${info.guard}]` : label;
}
const contains = (ancestor, node) => node.path.length > ancestor.path.length && ancestor.path.every((key, index) => node.path[index] === key);
function blockOf(node) {
	while (node && node.type === "parallel") node = node.parent;
	return node;
}
function describeMermaid(machine, options) {
	const json = machineToJSON(machine);
	const delays = isObject(json.delays) ? json.delays : {};
	const root = machine.root;
	const nodes = [];
	const collect = (node, nodeJson) => {
		nodes.push([node, nodeJson]);
		const childJson = isObject(nodeJson.states) ? nodeJson.states : {};
		for (const [key, child] of Object.entries(node.states)) collect(child, isObject(childJson[key]) ? childJson[key] : {});
	};
	collect(root, json);
	const transitionsOf = new Map(nodes.map(([node, nodeJson]) => [node, readTransitions(node, nodeJson, delays).filter((entry) => !("invoke" in entry))]));
	const used = /* @__PURE__ */ new Set(["root_start", "root_end"]);
	const allocate = (candidate) => {
		let id = candidate.replace(/[^A-Za-z0-9_]/g, "_");
		if (!/^[A-Za-z_]/.test(id) || MERMAID_RESERVED.has(id.toLowerCase())) id = `s_${id}`;
		let unique = id;
		for (let n = 2; used.has(unique); n++) unique = `${id}_${n}`;
		used.add(unique);
		return unique;
	};
	const keyCounts = /* @__PURE__ */ new Map();
	for (const [node] of nodes.slice(1)) keyCounts.set(node.key, (keyCounts.get(node.key) ?? 0) + 1);
	const ids = /* @__PURE__ */ new Map();
	const assign = (node, candidate) => {
		const id = allocate(candidate);
		ids.set(node, id);
		if (!Object.keys(node.states).length) return;
		for (const marker of [`${id}_start`, `${id}_end`]) {
			const holder = [...ids].find(([, held]) => held === marker)?.[0];
			if (holder) assign(holder, marker);
			else used.add(marker);
		}
	};
	const rootTargeted = [...transitionsOf.values()].some((list) => list.some((info) => info.targets.some((target) => target.node === root)));
	if (root.type === "parallel" || rootTargeted) assign(root, machine.id);
	for (const [node] of nodes.slice(1)) assign(node, keyCounts.get(node.key) === 1 ? node.key : node.path.join("_"));
	const edges = /* @__PURE__ */ new Map();
	const addEdge = (block, ...lines) => {
		const key = blockOf(block);
		edges.set(key, [...edges.get(key) ?? [], ...lines]);
	};
	const unknownIds = [];
	for (const [node, transitions] of transitionsOf) {
		if (!transitions.length) continue;
		let from = ids.get(node);
		if (from === void 0) {
			from = allocate("any_state");
			addEdge(root, `state "any state" as ${from}`);
		}
		for (const info of transitions) {
			const label = edgeLabel(info);
			const suffix = label ? ` : ${mermaidText(label)}` : "";
			for (const target of info.targets) if (target.node && ids.has(target.node)) {
				let block = node === root ? root : node.parent;
				while (block && !contains(block, target.node)) block = block.parent;
				addEdge(block, `${from} --> ${ids.get(target.node)}${suffix}`);
			} else {
				const id = allocate(`${from}_unknown`);
				unknownIds.push(id);
				addEdge(node === root ? root : node.parent, `state "${mermaidText(target.name)}" as ${id}`, `${from} --> ${id}${suffix}`);
			}
			if (info.unknown) {
				const id = allocate(`${from}_unknown`);
				unknownIds.push(id);
				addEdge(node === root ? root : node.parent, `state "?" as ${id}`, `${from} --> ${id}${suffix}`);
			}
		}
	}
	const inner = (node, nodeJson, pad) => {
		const lines = [];
		const initial = typeof nodeJson.initial === "string" ? node.states[nodeJson.initial] : void 0;
		if (node.type === "compound" && initial) lines.push(`${pad}[*] --> ${ids.get(initial)}`);
		const childJson = isObject(nodeJson.states) ? nodeJson.states : {};
		Object.entries(node.states).forEach(([key, child], index) => {
			if (node.type === "parallel" && index > 0) lines.push(`${pad}--`);
			lines.push(...declare(child, isObject(childJson[key]) ? childJson[key] : {}, pad));
		});
		for (const child of Object.values(node.states)) if (child.type === "final") lines.push(`${pad}${ids.get(child)} --> [*]`);
		for (const line of edges.get(node) ?? []) lines.push(`${pad}${line}`);
		return lines;
	};
	const historyIds = [];
	const declare = (node, nodeJson, pad) => {
		const id = ids.get(node);
		if (node.type === "history") {
			historyIds.push(id);
			return [`${pad}state "${nodeJson.history === "deep" ? "H*" : "H"}" as ${id}`];
		}
		if (node.type === "choice") {
			const lines = [`${pad}state ${id} <<choice>>`];
			if (id !== node.key) lines.push(`${pad}note right of ${id} : ${mermaidText(node.key)}`);
			return lines;
		}
		const lines = [];
		const labelled = id !== node.key;
		if (labelled) lines.push(`${pad}state "${mermaidText(node.key)}" as ${id}`);
		if (Object.keys(node.states).length) lines.push(`${pad}state ${id} {`, ...inner(node, nodeJson, `${pad}  `), `${pad}}`);
		else if (!labelled) lines.push(`${pad}${id}`);
		return lines;
	};
	const lines = ["stateDiagram-v2"];
	if (ids.has(root)) {
		lines.push(...declare(root, json, "  "));
		for (const line of edges.get(void 0) ?? []) lines.push(`  ${line}`);
	} else lines.push(...inner(root, json, "  "));
	if (unknownIds.length) lines.push("  classDef unknown stroke-dasharray:5", `  class ${unknownIds.join(",")} unknown`);
	if (historyIds.length) lines.push("  classDef history font-style:italic", `  class ${historyIds.join(",")} history`);
	const active = new Set(options.snapshot?.nodes.map((node) => node.id) ?? []);
	const activeIds = nodes.flatMap(([node]) => node !== root && active.has(node.id) ? [ids.get(node)] : []);
	if (activeIds.length) lines.push("  classDef active font-weight:bold,stroke-width:3px", `  class ${activeIds.join(",")} active`);
	return lines.join("\n");
}
function describeMachine(machine, options = {}) {
	if (options.format === "mermaid") return describeMermaid(machine, options);
	const json = machineToJSON(machine);
	const delays = isObject(json.delays) ? json.delays : {};
	const active = new Set(options.snapshot?.nodes.map((node) => node.id) ?? []);
	const source = options.source ?? false;
	const root = machine.root;
	const lines = [`Machine ${machine.id}`];
	if (root.description) lines.push(`Goal: ${root.description.trim()}`);
	const rootTransitions = transitionLines(root, json, delays, "  ", source);
	if (rootTransitions.length) lines.push("Any state:", ...rootTransitions);
	const initial = typeof json.initial === "string" ? ` (initial: ${json.initial})` : "";
	lines.push(`States${initial}${options.snapshot ? " (* = current)" : ""}:`);
	const walk = (node, nodeJson, depth) => {
		const pad = "  ".repeat(depth);
		const mark = active.has(node.id) ? `${pad.slice(2)}* ` : pad;
		lines.push(`${mark}${stateLine(node, nodeJson)}`);
		lines.push(...transitionLines(node, nodeJson, delays, `${pad}    `, source));
		const childJson = isObject(nodeJson.states) ? nodeJson.states : {};
		for (const [key, child] of Object.entries(node.states)) walk(child, isObject(childJson[key]) ? childJson[key] : {}, depth + 1);
	};
	const rootStates = isObject(json.states) ? json.states : {};
	for (const [key, child] of Object.entries(root.states)) walk(child, isObject(rootStates[key]) ? rootStates[key] : {}, 1);
	const events = eventLines(machine);
	if (events.length) lines.push("Events:", ...events);
	const helpers = Object.entries(options.helpers ?? {});
	if (helpers.length) {
		lines.push("Helpers:");
		for (const [name, helper] of helpers) lines.push(`  ${name}`, ...sourceLines(helper, "  "));
	}
	return lines.join("\n");
}
// src/wrap-workflow.ts
function typeOnly() {
	return { "~standard": {
		version: 1,
		vendor: "statelyai-agent",
		validate: (value) => ({ value })
	} };
}
function observeEffects(effects, send, signal, redact = (_name, _part, value) => value) {
	let calls = 0;
	return mapEffects(effects, (name, effect) => async (...args) => {
		signal.throwIfAborted();
		const call = calls++;
		send({
			type: "effect.call",
			name,
			call,
			args: toJsonValue(redact(name, "args", args)) ?? []
		});
		const done = (result) => send({
			type: "effect.done",
			name,
			call,
			result: toJsonValue(redact(name, "result", result)) ?? null
		});
		const failed = (error) => send({
			type: "effect.error",
			name,
			call,
			error: toJsonValue(redact(name, "error", error)) ?? null
		});
		let result;
		try {
			result = await effect(...args);
		} catch (error) {
			failed(error);
			throw error;
		}
		if (isAsyncIterable(result)) return observeStream(result, done, failed);
		done(result);
		return result;
	});
}
function observeStream(stream, done, failed) {
	const chunks = [];
	let settled = false;
	const settle = (outcome) => {
		if (settled) return;
		settled = true;
		if ("error" in outcome) failed(outcome.error);
		else done(outcome.returned === void 0 ? chunks : {
			chunks,
			returned: outcome.returned
		});
	};
	const observe = (source) => {
		const step = async (run) => {
			try {
				const next = await run();
				if (next.done) settle({ returned: next.value });
				else chunks.push(next.value);
				return next;
			} catch (error) {
				settle({ error });
				throw error;
			}
		};
		return {
			next: (...args) => step(() => source.next(...args)),
			return: async (value) => {
				let result;
				try {
					result = source.return ? await source.return(value) : {
						done: true,
						value
					};
				} catch (error) {
					settle({ error });
					throw error;
				}
				if (result.done) settle({});
				else chunks.push(result.value);
				return result;
			},
			...source.throw && { throw: (error) => step(() => source.throw(error)) }
		};
	};
	const self = typeof stream.next === "function" ? observe(stream) : void 0;
	const iterate = () => {
		try {
			const iterator = stream[Symbol.asyncIterator]();
			return self && iterator === stream ? self : observe(iterator);
		} catch (error) {
			settle({ error });
			throw error;
		}
	};
	return new Proxy(stream, { get(target, property) {
		if (property === Symbol.asyncIterator) return iterate;
		if (self && (property === "next" || property === "return" || property === "throw")) return self[property];
		const value = Reflect.get(target, property, target);
		return typeof value === "function" ? value.bind(target) : value;
	} });
}
function ownCopy(value) {
	const hidden = { found: false };
	if (!isPlainData(value, /* @__PURE__ */ new WeakSet(), hidden)) return value;
	if (hidden.found) return contextCopy(value);
	try {
		return structuredClone(value);
	} catch {
		return value;
	}
}
const copiedFrom = /* @__PURE__ */ new WeakMap();
function contextCopy(value, seen = /* @__PURE__ */ new Map()) {
	if (value === null || typeof value !== "object") return value;
	if (seen.has(value)) return seen.get(value);
	const proto = Object.getPrototypeOf(value);
	const isArray = Array.isArray(value);
	if (!isArray && proto !== Object.prototype && proto !== null) return value;
	const copy = isArray ? [] : Object.create(proto);
	seen.set(value, copy);
	for (const key of Reflect.ownKeys(value)) {
		if (isArray && key === "length") continue;
		const descriptor = Object.getOwnPropertyDescriptor(value, key);
		if ("value" in descriptor) descriptor.value = contextCopy(descriptor.value, seen);
		Object.defineProperty(copy, key, descriptor);
	}
	if (isArray) copy.length = value.length;
	return copy;
}
function inputCopy(input) {
	const copy = contextCopy(input);
	if (copy !== input && typeof copy === "object" && copy !== null) copiedFrom.set(copy, input);
	return copy;
}
function isBuiltinView(value) {
	const proto = Object.getPrototypeOf(value);
	if (proto === DataView.prototype) return true;
	const tag = value[Symbol.toStringTag];
	const ctor = tag ? globalThis[tag] : void 0;
	return typeof ctor === "function" && proto === ctor.prototype;
}
function isPlainData(value, seen, hidden) {
	if (typeof value === "function") return false;
	if (value === null || typeof value !== "object") return true;
	if (seen.has(value)) return true;
	seen.add(value);
	if (value instanceof Date || value instanceof RegExp) return true;
	if (ArrayBuffer.isView(value)) return isBuiltinView(value);
	if (value instanceof Map || value instanceof Set) return [...value.entries()].every((entry) => entry.every((v) => isPlainData(v, seen, hidden)));
	const proto = Object.getPrototypeOf(value);
	if (proto !== Object.prototype && proto !== Array.prototype && proto !== null) return false;
	if (Reflect.ownKeys(value).length - Object.keys(value).length !== (Array.isArray(value) ? 1 : 0)) hidden.found = true;
	return Reflect.ownKeys(value).every((key) => {
		if (Array.isArray(value) && key === "length") return true;
		const descriptor = Object.getOwnPropertyDescriptor(value, key);
		return !("value" in descriptor) || isPlainData(descriptor.value, seen, hidden);
	});
}
function workflowLogic(run, effects, runSignal, redact, live) {
	return createAsyncLogic({ run: async ({ input: contextInput, self, signal }) => {
		const input = typeof contextInput === "object" && contextInput !== null && copiedFrom.has(contextInput) ? copiedFrom.get(contextInput) : contextInput;
		const parent = self._parent;
		const combined = runSignal ? AbortSignal.any([runSignal, signal]) : signal;
		return run(ownCopy(input), observeEffects(effects, (event) => parent?.send(event), combined, redact), {
			signal: combined,
			live
		});
	} });
}
function createWrappedMachine(id, version, workflow) {
	return setupAgent({
		actors: { workflow },
		context: typeOnly(),
		input: typeOnly(),
		output: typeOnly(),
		events: {
			"effect.call": typeOnly(),
			"effect.done": typeOnly(),
			"effect.error": typeOnly()
		}
	}).createMachine({
		id,
		version,
		context: ({ input }) => ({
			input: inputCopy(input),
			calls: 0,
			failures: 0
		}),
		initial: "running",
		states: {
			running: {
				description: "The wrapped workflow runs as one black-box actor.",
				invoke: {
					src: "workflow",
					input: ({ context }) => context.input,
					onDone: ({ output }) => ({
						target: "done",
						context: { output }
					})
				},
				on: {
					"effect.call": ({ context }) => ({ context: { calls: context.calls + 1 } }),
					"effect.done": () => ({}),
					"effect.error": ({ context }) => ({ context: { failures: context.failures + 1 } })
				}
			},
			done: {
				type: "final",
				output: ({ context }) => context.output
			}
		}
	});
}
function wrapWorkflow(config) {
	const machine = createWrappedMachine(config.id, config.version ?? "1", workflowLogic(config.run, config.effects, void 0, config.redact));
	return {
		machine,
		async run(input, ...args) {
			const options = args[0] ?? {};
			const { effects: overrides, recorder, recordOptions, live, ...runOptions } = options;
			let effects = {
				...mapEffects(config.effects, (_name, effect) => effect),
				...overrides ? mapEffects(overrides, (_name, effect) => effect) : {}
			};
			if (recorder) effects = mapEffects(effects, (name, effect) => recorder.fn(name, effect, recordOptions?.[name]));
			const { signal: _signal, ...agentOptions } = runOptions;
			const result = await runAgent(machine, {
				...agentOptions,
				input,
				actors: { workflow: workflowLogic(config.run, effects, options.signal, config.redact, live) }
			});
			if (result.status === "done") {
				const output = result.output;
				recorder?.output(output);
				return output;
			}
			if (result.status === "error") throw result.error;
			throw new AgentError("workflow-idle", `wrapWorkflow '${config.id}': the run settled idle, which a wrapped workflow never should.`);
		}
	};
}
// src/provide-executors.ts
function provideExecutors(machine, executors, options = {}) {
	const bindOptions = {
		onChunk: options.onChunk,
		onTrace: options.onTrace
	};
	const withActors = (target, actors) => target.provide({ actors });
	const provided = options.actors ? withActors(machine, options.actors) : machine;
	const effectiveSources = provided.sources.actors;
	const wrappedSources = {};
	const invokedSrcs = getConfiguredInvokeSrcs(provided);
	for (const [key, logic] of Object.entries(effectiveSources)) {
		if (isStateMachineLogic(logic)) {
			if (invokedSrcs.has(key)) assertChildBindable(logic, executors, key, /* @__PURE__ */ new Set([provided]));
			const rebound = bindChildMachineForProvide(logic, executors, bindOptions, /* @__PURE__ */ new Set([provided]));
			if (rebound !== logic) wrappedSources[key] = rebound;
			continue;
		}
		const requirement = executorRequirementOf(logic);
		if (!requirement) continue;
		const binding = {
			...requirement,
			bind: () => isActLogic(logic) ? bindActForProvide(provided, executors, bindOptions) : isDecisionLogic(logic) ? bindDecisionForProvide(provided, logic, executors, bindOptions) : bindTextForProvide(provided, logic, executors, bindOptions)
		};
		if (executorBoundLogics.has(logic)) continue;
		if (!executors[binding.executorKey]) {
			if (invokedSrcs.has(key)) throw missingExecutorError(key, binding.kind, binding.executorKey);
			continue;
		}
		wrappedSources[key] = binding.bind();
	}
	return withActors(provided, wrappedSources);
}
function executorRequirementOf(logic) {
	if (isActLogic(logic)) return {
		executorKey: "generateText",
		kind: "text"
	};
	if (isDecisionLogic(logic)) return {
		executorKey: "decide",
		kind: "decision"
	};
	if (isTextLogic(logic)) return logic.mode === "stream" ? {
		executorKey: "streamText",
		kind: "streaming text"
	} : {
		executorKey: "generateText",
		kind: "text"
	};
}
function assertChildBindable(childMachine, executors, path, visited) {
	if (visited.has(childMachine)) return;
	const nextVisited = /* @__PURE__ */ new Set([...visited, childMachine]);
	const sources = childMachine.sources.actors;
	for (const src of getConfiguredInvokeSrcs(childMachine)) {
		const logic = sources[src];
		if (!logic) continue;
		if (isStateMachineLogic(logic)) {
			assertChildBindable(logic, executors, `${path} > ${src}`, nextVisited);
			continue;
		}
		const requirement = executorRequirementOf(logic);
		if (!requirement || executorBoundLogics.has(logic)) continue;
		if (!executors[requirement.executorKey]) throw missingExecutorError(`${path} > ${src}`, requirement.kind, requirement.executorKey);
	}
}
function missingExecutorError(src, kind, executor) {
	return /* @__PURE__ */ new Error(`provideExecutors: actor source '${src}' is a ${kind} source but no '${executor}' executor was provided. Add it to the executors object, or bind the source with its own executor (logic.withExecutor(...)) before calling provideExecutors.`);
}
export { ACT_STATE_EXITED, AGENT_USAGE_EVENT_TYPE, AgentDecisionExhaustedError, AgentError, AgentEventLogConflictError, AgentInvalidEventPayloadError, AgentMachineVersionMismatchError, AgentMaxModelCallsExceededError, AgentSnapshotDivergedError, AgentSnapshotInvalidError, AgentTruncatedError, DEFAULT_ACT_MAX_STEPS, assistantMessage, bindRequestExecutor, createAgentInbox, createAgentRuntime, createAgentSchemas, createDecisionLogic, createDecisionRequest, createTextLogic, decideNext, describeMachine, eventFromInteraction, getAcceptedEvents, getAgentOutputMode, getAgentSchemas, getCallFinishReason, getCallUsage, getInteraction, getJsonSchema, getJsonSchemaSync, getMessageText, getStateMeta, getStatePath, interactionMetaSchema, isAgentIdle, isAgentMessages, isStandardSchema, messagesSchema, parseAgentEvent, parseOutput, parseProviderOutput, provideExecutors, providerOutputSchema, renderDecisionAttempts, resolveDecision, runAgent, serializeTraceEvent, setupAgent, systemMessage, toolMessage, traceTransitions, userMessage, wrapWorkflow };
