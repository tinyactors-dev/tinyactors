import { createAsyncLogic, TimeoutError } from './xstate-actors.development.esm.js';
export { TimeoutError, createAsyncLogic, createCallbackLogic, createEmptyActor, createEventObservableLogic, createObservableLogic, createStepLogic } from './xstate-actors.development.esm.js';
import { m as matchesEventDescriptor, t as toArray, d as diagnoseAuthorConfig, p as parseDelayToMilliseconds, a as assertUnreservedSourceName, r as reject, i as isAtomicStateNode, P as ProcessingStatus, g as getAllStateNodes, b as getStateNodes, c as resolveInvokedActorLogic, e as isActorRefLike, f as createMachineSnapshot, h as diagnoseSetupConfig, j as createActor, k as encodeAddressSegment, s as systemLogicMetadata, X as XSTATE_ATTACHED_FORWARD, l as getActorIdPrefix, n as finalizeTransitionResult, o as getTimerKey, q as isSerializedActorRef, u as readTimerKey, v as XSTATE_STOP_EFFECT, w as XSTATE_STOP, x as createDoneActorEvent, y as createErrorActorEvent, z as serializeTimerKey, A as matchesTimerKey, B as isMachineSnapshot, C as listenerLogic, D as subscriptionLogic } from './createActor-5e70ff4b.development.esm.js';
export { G as Actor, I as InfiniteTransitionError, p as _parseDelayToMilliseconds, J as _toObserver, j as createActor, E as createListenerLogic, F as createSubscriptionLogic, M as deliverEvent, K as executeEffects, b as getStateNodes, L as isBuiltInExecutableEffect, B as isMachineSnapshot, H as matchesState, N as runStep, O as stopActor, Q as terminateActor } from './createActor-5e70ff4b.development.esm.js';
import { S as StateMachine, h as historicalEventSchema, s as snapshotSchema, u as upgradeLegacySystemSnapshot } from './legacySnapshot-828bb87a.development.esm.js';
export { I as InvalidSnapshotError, S as StateMachine, a as StateNode, e as eventSchema } from './legacySnapshot-828bb87a.development.esm.js';
export { i as isTypeSchema, t as types } from './schema.types-1cd4652e.development.esm.js';
export { d as describeExecutableEffect, b as getInitialMicrosteps, g as getMicrosteps, c as getNextTransitions, a as initialTransition, i as isUnhandled, t as transition } from './effectDescriptor-d546e30d.development.esm.js';

/**
 * Asserts that the given event object is of the specified type or types. Throws
 * an error if the event object is not of the specified types.
 *
 * @example
 *
 * ```ts
 * // ...
 * entry: ({ event }) => {
 *   assertEvent(event, 'doNothing');
 *   // event is { type: 'doNothing' }
 * },
 * // ...
 * exit: ({ event }) => {
 *   assertEvent(event, 'greet');
 *   // event is { type: 'greet'; message: string }
 *
 *   assertEvent(event, ['greet', 'notify']);
 *   // event is { type: 'greet'; message: string }
 *   // or { type: 'notify'; message: string; level: 'info' | 'error' }
 * },
 * ```
 * @public
 */
function assertEvent(event, type) {
  const types = toArray(type);
  const matches = types.some(descriptor => matchesEventDescriptor(event.type, descriptor));
  if (!matches) {
    throw new Error(`Expected event ${JSON.stringify(event)} to have ${types.length === 1 ? `type matching "${types[0]}"` : `one of types matching "${types.join('", "')}"`}` );
  }
}

/**
 * Creates a state machine (statechart) with the given configuration.
 *
 * The state machine represents the pure logic of a state machine actor.
 *
 * @example
 *
 * ```ts
 * import { createMachine } from 'xstate';
 *
 * const lightMachine = createMachine({
 *   id: 'light',
 *   initial: 'green',
 *   states: {
 *     green: {
 *       on: {
 *         TIMER: { target: 'yellow' }
 *       }
 *     },
 *     yellow: {
 *       on: {
 *         TIMER: { target: 'red' }
 *       }
 *     },
 *     red: {
 *       on: {
 *         TIMER: { target: 'green' }
 *       }
 *     }
 *   }
 * });
 *
 * const lightActor = createActor(lightMachine);
 * lightActor.start();
 *
 * lightActor.send({ type: 'TIMER' });
 * ```
 *
 * @param config The state machine configuration.
 * @param options DEPRECATED: use `setup({ ... })` or `machine.provide({ ... })`
 *   to provide machine sources instead.
 * @public
 */
// Overload 1: With schemas.context — context type inferred from schema

// Overload 2: Without schemas.context — context type inferred from config.context

// Implementation
function createMachine(config, ...rest) {
  if (rest[0] !== undefined) {
    throw new Error('createMachine(config) takes one argument; the second argument (implementations) was removed. Declare implementations with setup({ actions, guards, actors, delays }).createMachine(config), or pass them to machine.provide({ ... }).' );
  }
  diagnoseAuthorConfig(config);
  return new StateMachine(config);
}

/**
 * Builds a machine from a config produced by a compiler (JSON, SCXML) without
 * running the author-config v5 diagnostics.
 *
 * @experimental Used by `@xstate/scxml`; not part of the stable API.
 */
function createMachineFromCompiledConfig(config, validator) {
  return new StateMachine(config, undefined, validator);
}

/** @public */
function createStateConfig(config) {
  return config;
}

/**
 * Machine-definition serialization.
 *
 * `machineConfigToJSON` converts a machine config into a JSON-safe structure
 * (the `MachineJSON` shape accepted by `machineFromJSON`). The boundary
 * between serializable structure and runtime sources is explicit: functions are
 * represented as `@code` source objects, while actor logic, runtime schemas,
 * and other non-data runtime values are omitted.
 */

/** @public */

/** @experimental */

/**
 * Reports code expressions and values that need runtime bindings or are
 * omitted when exporting a definition. Does not call function values.
 *
 * @experimental
 */
function getMachineSerializationDiagnostics(machine) {
  const diagnostics = [];
  const ancestors = new Set();
  const visit = (value, path, runtimeSource = false) => {
    const report = (code, message) => diagnostics.push({
      code,
      path,
      message
    });
    if (typeof value === 'function') {
      report(runtimeSource ? 'runtime-source' : 'code-expression', runtimeSource ? 'Supply this named implementation when reviving the definition.' : 'This function becomes source text and requires an evaluator and its dependencies.');
      return;
    }
    if (value === undefined || typeof value === 'bigint' || typeof value === 'symbol') {
      report('omitted-value', 'This value is omitted from the exported definition.');
      return;
    }
    if (typeof value === 'number' && !Number.isFinite(value)) {
      report('unsupported-value', 'Nonfinite numbers do not retain their value in JSON.');
      return;
    }
    if (!value || typeof value !== 'object') return;
    if (isActorLogic(value)) {
      const named = typeof value.id === 'string';
      report(named ? 'runtime-source' : 'omitted-value', named ? 'Supply the actor implementation under its source ID when reviving.' : 'This actor has no named source; an invocation using it is omitted.');
      return;
    }
    if (isRuntimeSchema(value)) {
      report('omitted-value', 'Runtime schemas are omitted; supply runtime schemas again when reviving.');
      return;
    }
    if (ancestors.has(value)) {
      report('unsupported-value', 'Cyclic data cannot be exported as a JSON definition.');
      return;
    }
    if (!Array.isArray(value) && Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null) {
      report('omitted-value', 'Class instances are omitted from the exported definition.');
      return;
    }
    if (Object.hasOwn(value, '@code')) {
      report('code-expression', 'This source expression requires an evaluator and its dependencies.');
      return;
    }
    ancestors.add(value);
    for (const [key, entry] of Object.entries(value)) {
      const pointer = `${path}/${key.replaceAll('~', '~0').replaceAll('/', '~1')}`;
      const sourceEntry = /^\/(actions|guards|actors|delays)$/.test(path);
      visit(entry, pointer, sourceEntry);
    }
    ancestors.delete(value);
  };
  visit(machine._json ?? machine.config, '');
  return diagnostics;
}

/**
 * Returns the JSON-serializable definition of a machine.
 *
 * Inline functions are represented as `{ "@code": string, "@lang": "ts" }`. A
 * machine created via `machineFromJSON` returns a copy of its original
 * JSON config (lossless round-trip):
 *
 * ```ts
 * import { machineToJSON, machineFromJSON } from 'xstate';
 *
 * const json = machineToJSON(machine);
 * const revived = machineFromJSON(
 *   JSON.parse(JSON.stringify(json))
 * );
 * ```
 *
 * @public
 */
function machineToJSON(machine) {
  const json = machine._json;
  return json ? cloneJSON(json) : machineConfigToJSON(machine.config);
}

/**
 * Copies the arrays and plain objects of a JSON definition, so that a machine
 * and its callers never share them.
 */
function cloneJSON(value) {
  if (Array.isArray(value)) {
    return value.map(cloneJSON);
  }
  if (value === null || typeof value !== 'object' || Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null) {
    return value;
  }
  return Object.fromEntries(Object.entries(value).map(([key, entry]) => [key, cloneJSON(entry)]));
}

// eslint-disable-next-line @typescript-eslint/no-unsafe-function-type
function codeExpression(fn) {
  return {
    '@code': fn.toString(),
    '@lang': 'ts'
  };
}
function isActorLogic(value) {
  return !!value && typeof value === 'object' && typeof value.transition === 'function' && typeof value.getInitialSnapshot === 'function';
}
function isRuntimeSchema(value) {
  return !!value && typeof value === 'object' && '~standard' in value;
}

/** JSON-safe deep copy of a plain value; functions become code expressions. */
function valueToJSON(value) {
  if (typeof value === 'function') {
    return codeExpression(value);
  }
  if (value === null || typeof value !== 'object') {
    return typeof value === 'bigint' || typeof value === 'symbol' ? undefined : value;
  }
  if (isActorLogic(value)) {
    return undefined;
  }
  if (isRuntimeSchema(value)) {
    return undefined;
  }
  if (Array.isArray(value)) {
    return value.map(valueToJSON).filter(item => item !== undefined);
  }
  if (Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null) {
    // Class instances (actor logic, schemas, dates, ...) are not portable.
    return undefined;
  }
  const result = {};
  for (const key of Object.keys(value)) {
    const v = value[key];
    if (v !== undefined) {
      const jsonValue = valueToJSON(v);
      if (jsonValue !== undefined) {
        Object.defineProperty(result, key, {
          value: jsonValue,
          enumerable: true,
          writable: true,
          configurable: true
        });
      }
    }
  }
  return result;
}
function invokeToJSON(invoke) {
  if (Array.isArray(invoke)) {
    const values = invoke.map(invokeToJSON).filter(value => value !== undefined);
    return values.length ? values : undefined;
  }
  const def = invoke;
  const result = {};
  for (const key of Object.keys(def)) {
    const value = def[key];
    if (value === undefined) {
      continue;
    }
    result[key] = key === 'src' && typeof value !== 'string' ? value.id : valueToJSON(value);
    if (result[key] === undefined) {
      delete result[key];
    }
  }
  return result.src === undefined ? undefined : result;
}
function sourcesToJSON(map) {
  if (!map) {
    return undefined;
  }
  const result = {};
  for (const key of Object.keys(map)) {
    const value = map[key];
    if (typeof value === 'function') {
      result[key] = undefined;
    } else {
      result[key] = valueToJSON(value);
    }
    if (result[key] === undefined) {
      delete result[key];
    }
  }
  return result;
}
function stateNodeConfigToJSON(config) {
  const result = {};
  for (const key of Object.keys(config)) {
    if (key === 'states' || key === 'invoke') {
      continue;
    }
    const value = config[key];
    if (value !== undefined) {
      result[key] = valueToJSON(value);
    }
  }
  if (config.invoke !== undefined) {
    const invoke = invokeToJSON(config.invoke);
    if (invoke !== undefined) {
      result.invoke = invoke;
    }
  }
  if (config.states) {
    const states = {};
    for (const key of Object.keys(config.states)) {
      states[key] = stateNodeConfigToJSON(config.states[key]);
    }
    result.states = states;
  }
  return result;
}

/**
 * Converts a machine config (as passed to `createMachine`) to its JSON-safe
 * definition.
 *
 * @public
 */
function machineConfigToJSON(config) {
  const result = stateNodeConfigToJSON(config);
  const internalEvents = Object.keys(config.schemas?.internalEvents ?? {});
  // Only declared internal events are serialized; a stray top-level
  // `internalEvents` key on the config (removed author API) never leaks.
  delete result.internalEvents;
  if (internalEvents.length) {
    result.internalEvents = internalEvents;
  }
  if (config.schemas) {
    const schemas = {};
    for (const key of Object.keys(config.schemas)) {
      const value = config.schemas[key];
      if (value && typeof value === 'object' && !('~standard' in value)) {
        // Map-form schemas (events/emitted): preserve event-type keys.
        schemas[key] = sourcesToJSON(value);
      } else {
        schemas[key] = valueToJSON(value);
      }
      if (schemas[key] === undefined) {
        delete schemas[key];
      }
    }
    result.schemas = schemas;
  }
  for (const key of ['actions', 'guards', 'actors', 'delays']) {
    if (config[key]) {
      const value = sourcesToJSON(config[key]);
      if (value && Object.keys(value).length) {
        result[key] = value;
      } else {
        delete result[key];
      }
    }
  }
  return result;
}

function delayToMs(delay) {
  // Preserve the numeric fallback for saved delay values.
  const parsedDelay = parseDelayToMilliseconds(delay, false);
  if (parsedDelay !== undefined) return parsedDelay;
  return typeof delay === 'string' ? parseFloat(delay) || 0 : delay;
}

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/**
 * A JSON machine definition. A definition with a `version` must also have an
 * `id`: persisted snapshots record the machine's `{ id, version }`.
 *
 * @public
 */

function isExpression(value) {
  return !!value && typeof value === 'object' && typeof value['@expr'] === 'string';
}
function isCode(value) {
  return !!value && typeof value === 'object' && typeof value['@code'] === 'string';
}
function isResolvable(value) {
  return isExpression(value) || isCode(value);
}
function containsResolvable(value) {
  return isResolvable(value) || !!value && typeof value === 'object' && Object.values(value).some(containsResolvable);
}
function isBuiltInActionType(type) {
  return type.startsWith('@xstate.');
}
function toPath(parent, key) {
  return typeof key === 'number' ? `${parent}[${key}]` : `${parent}.${key}`;
}
function extractSerializableDelays(delays) {
  const result = {};
  if (!delays) {
    return result;
  }
  for (const key of Object.keys(delays)) {
    const value = delays[key];
    if (typeof value === 'number') {
      result[key] = value;
    } else if (value && typeof value === 'object' && typeof value.duration === 'number') {
      result[key] = value.duration;
    }
  }
  return result;
}
function mergeSources(json, sources) {
  return {
    actions: sources.actions ?? {},
    guards: sources.guards ?? {},
    actors: sources.actors ?? {},
    delays: {
      ...extractSerializableDelays(json.delays),
      ...(sources.delays ?? {})
    },
    evaluators: sources.evaluators ?? {}
  };
}
function createExpressionResolver(expressionLanguage, sources) {
  function getEvaluator(value, path) {
    const lang = value['@lang'] ?? expressionLanguage;
    if (!lang) {
      throw new Error(`Missing @exprLang for expression at ${path}`);
    }
    const evaluator = sources.evaluators[lang];
    if (!evaluator) {
      throw new Error(`Missing evaluator for @lang '${lang}' at ${path}`);
    }
    return evaluator;
  }
  function evaluateResolvable(value, slot, scope, path) {
    const kind = isExpression(value) ? 'expr' : 'code';
    const source = isExpression(value) ? value['@expr'] : value['@code'];
    return getEvaluator(value, path)({
      source,
      kind,
      slot,
      scope,
      path
    });
  }
  function resolveValue(value, slot, scope, path) {
    if (isResolvable(value)) {
      return evaluateResolvable(value, slot, scope, path);
    }
    if (Array.isArray(value)) {
      return value.map((item, index) => resolveValue(item, slot, scope, toPath(path, index)));
    }
    if (!value || typeof value !== 'object') {
      return value;
    }
    const result = {};
    for (const key of Object.keys(value)) {
      result[key] = resolveValue(value[key], slot, scope, toPath(path, key));
    }
    return result;
  }
  function makeScope(x, extra) {
    return {
      context: x.context,
      event: x.event,
      input: x.input,
      self: x.self,
      children: x.children,
      params: x.params,
      // Named sources, so revived `@code` can call `guards.name(...)` and
      // `enq(actions.name)` like the code-authored function it came from.
      actions: x.actions,
      actors: x.actors,
      guards: x.guards,
      delays: x.delays,
      reject: x.reject,
      ...extra
    };
  }
  function getDurationConfig(value, path) {
    if (!isResolvable(value)) {
      return value;
    }
    return args => delayToMs(resolveValue(value, 'delay', makeScope(args), path));
  }
  function assertResolvable(value, path) {
    if (isResolvable(value)) {
      getEvaluator(value, path);
      return;
    }
    if (Array.isArray(value)) {
      value.forEach((item, index) => assertResolvable(item, toPath(path, index)));
      return;
    }
    if (!value || typeof value !== 'object') {
      return;
    }
    for (const key of Object.keys(value)) {
      assertResolvable(value[key], toPath(path, key));
    }
  }
  return {
    evaluateResolvable,
    resolveValue,
    makeScope,
    getDurationConfig,
    assertResolvable
  };
}
function toActionArray(actions) {
  return actions === undefined ? [] : Array.isArray(actions) ? actions : [actions];
}
function validateChoiceConfig(choice, path) {
  if (!Array.isArray(choice)) {
    return;
  }
  choice.forEach((branch, index) => {
    if (branch.when === undefined && index !== choice.length - 1) {
      throw new Error(`Choice fallback branch at ${path}[${index}] must be last.`);
    }
  });
}
const transitionJSONKeys = ['reject', 'target', 'matches', 'context', 'actions', 'guard', 'description', 'reenter', 'meta', 'input'];
const stateNodeJSONKeys = ['id', 'key', 'type', 'initial', 'states', 'on', 'onError', 'after', 'always', 'choice', 'route', 'invoke', 'entry', 'exit', 'meta', 'description', 'tags', 'input', 'timeout', 'onTimeout', 'history', 'target', 'output', 'context'];
const machineJSONOnlyKeys = ['@exprLang', 'version', 'actions', 'guards', 'actors', 'delays', 'schemas', 'internalEvents'];
function assertKnownKeys(value, allowedKeys, path) {
  for (const key of Object.keys(value)) {
    if (!allowedKeys.includes(key)) {
      throw new Error(`Unknown key "${key}" at ${path}`);
    }
  }
}
function assertMachineJSON(json, resolvedSources, expressionResolver) {
  const {
    assertResolvable
  } = expressionResolver;
  const stateIdRefs = [];
  function assertCondition(condition, path, stack = []) {
    if (!condition) {
      return;
    }
    if (isResolvable(condition)) {
      assertResolvable(condition, path);
      return;
    }
    assertResolvable(condition.params, `${path}.params`);
    if (json.guards?.[condition.type]) {
      if (stack.includes(condition.type)) {
        throw new Error(`Circular guard reference: ${stack.concat(condition.type).join(' -> ')}`);
      }
      assertCondition(json.guards[condition.type].when, `$.guards.${condition.type}.when`, stack.concat(condition.type));
      return;
    }
    if (resolvedSources.guards[condition.type]) {
      return;
    }
    const params = condition.params;
    if (condition.type === '@xstate.not') {
      if (!params?.guard) {
        throw new Error(`Missing guard at ${path}.params.guard`);
      }
      assertCondition(params.guard, `${path}.params.guard`, stack);
      return;
    }
    if (condition.type === '@xstate.stateIn') {
      if (typeof params?.stateId === 'string') {
        stateIdRefs.push({
          stateId: params.stateId,
          path: `${path}.params.stateId`
        });
      } else if (!isResolvable(params?.stateId)) {
        throw new Error(`Missing state ID at ${path}.params.stateId`);
      }
      return;
    }
    throw new Error(`Missing guard source "${condition.type}"`);
  }
  function assertAction(action, path, stack = []) {
    if (isResolvable(action)) {
      assertResolvable(action, path);
      return;
    }
    if (!action || typeof action.type !== 'string') {
      throw new Error(`Invalid action at ${path}`);
    }
    assertResolvable(action.params, `${path}.params`);
    if (isBuiltInActionType(action.type)) {
      assertResolvable(action, path);
      return;
    }
    const definition = json.actions?.[action.type];
    if (definition) {
      if (stack.includes(action.type)) {
        throw new Error(`Circular action reference: ${stack.concat(action.type).join(' -> ')}`);
      }
      const definitions = Array.isArray(definition) ? definition : [definition];
      definitions.forEach((item, index) => assertAction(item, `${path}.actions.${action.type}${definitions.length > 1 ? `[${index}]` : ''}`, stack.concat(action.type)));
      return;
    }
    if (!resolvedSources.actions[action.type]) {
      throw new Error(`Missing action source "${action.type}"`);
    }
  }
  function assertActions(actions, path) {
    toActionArray(actions).forEach((action, index) => assertAction(action, `${path}[${index}]`));
  }
  function assertTransition(transition, path) {
    const transitions = Array.isArray(transition) ? transition : transition ? [transition] : [];
    transitions.forEach((t, index) => {
      const transitionPath = Array.isArray(transition) ? `${path}[${index}]` : path;
      if (isResolvable(t)) {
        assertResolvable(t, transitionPath);
        return;
      }
      if (!t || typeof t !== 'object') {
        throw new Error(typeof t === 'string' ? `Invalid transition at ${transitionPath}: use { "target": ${JSON.stringify(t)} } instead of a string` : `Invalid transition at ${transitionPath}`);
      }
      assertKnownKeys(t, transitionJSONKeys, transitionPath);
      if (t.reject !== undefined) {
        reject(t.reject);
        if (t.target !== undefined || t.context !== undefined || t.actions !== undefined || t.input !== undefined || t.reenter !== undefined) {
          throw new Error(`Rejecting transition at ${transitionPath} cannot have target, context, actions, input, or reenter.`);
        }
        assertResolvable(t.reject, `${transitionPath}.reject`);
      }
      assertCondition(t.guard, `${transitionPath}.guard`);
      assertActions(t.actions, `${transitionPath}.actions`);
      assertResolvable(t.context, `${transitionPath}.context`);
      assertResolvable(t.input, `${transitionPath}.input`);
    });
  }
  function assertStateNode(node, path) {
    assertKnownKeys(node, path === '$' ? [...stateNodeJSONKeys, ...machineJSONOnlyKeys] : stateNodeJSONKeys, path);
    if ((node.type === 'history' || node.history !== undefined) && !(typeof node.target === 'string' && node.target.trim().length > 0 || Array.isArray(node.target) && node.target.length > 0 && node.target.every(target => target.trim().length > 0))) {
      throw new Error(`History state at ${path} must declare a non-empty target.`);
    }
    assertResolvable(node.context, `${path}.context`);
    assertResolvable(node.input, `${path}.input`);
    assertResolvable(node.output, `${path}.output`);
    assertResolvable(node.timeout, `${path}.timeout`);
    assertActions(node.entry, `${path}.entry`);
    assertActions(node.exit, `${path}.exit`);
    if (node.type === 'choice') {
      if (!node.choice) {
        throw new Error(`Choice state at ${path} must declare choice.`);
      }
      if (Array.isArray(node.choice)) {
        validateChoiceConfig(node.choice, `${path}.choice`);
        node.choice.forEach((branch, index) => {
          assertCondition(branch.when, `${path}.choice[${index}].when`);
          assertResolvable(branch.context, `${path}.choice[${index}].context`);
          assertResolvable(branch.input, `${path}.choice[${index}].input`);
        });
      } else {
        assertResolvable(node.choice, `${path}.choice`);
      }
    }
    if (isResolvable(node.route)) {
      assertResolvable(node.route, `${path}.route`);
    }
    if (node.invoke) {
      const invokes = Array.isArray(node.invoke) ? node.invoke : [node.invoke];
      invokes.forEach((invoke, index) => {
        const invokePath = `${path}.invoke${Array.isArray(node.invoke) ? `[${index}]` : ''}`;
        if (!resolvedSources.actors[invoke.src]) {
          throw new Error(`Missing actor source "${invoke.src}"`);
        }
        assertResolvable(invoke.input, `${invokePath}.input`);
        assertResolvable(invoke.timeout, `${invokePath}.timeout`);
        assertTransition(invoke.onDone, `${invokePath}.onDone`);
        assertTransition(invoke.onError, `${invokePath}.onError`);
        assertTransition(invoke.onSnapshot, `${invokePath}.onSnapshot`);
        assertTransition(invoke.onTimeout, `${invokePath}.onTimeout`);
      });
    }
    if (node.on) {
      for (const descriptor of Object.keys(node.on)) {
        assertTransition(node.on[descriptor], `${path}.on.${descriptor}`);
      }
    }
    if (node.after) {
      for (const delay of Object.keys(node.after)) {
        if (Number.isNaN(Number(delay)) && parseDelayToMilliseconds(delay) === undefined && !json.delays?.[delay] && !resolvedSources.delays[delay] && json.delays?.[delay] !== 0 && (json.delays?.[delay] !== undefined || resolvedSources.delays[delay] !== 0)) {
          throw new Error(`Missing delay source "${delay}"`);
        }
        assertTransition(node.after[delay], `${path}.after.${delay}`);
      }
    }
    assertTransition(node.always, `${path}.always`);
    assertTransition(node.onError, `${path}.onError`);
    assertTransition(node.onTimeout, `${path}.onTimeout`);
    if (node.states) {
      for (const key of Object.keys(node.states)) {
        assertStateNode(node.states[key], `${path}.states.${key}`);
      }
    }
  }
  for (const kind of ['actions', 'guards', 'delays']) {
    for (const key of Object.keys(json[kind] ?? {})) {
      assertUnreservedSourceName(kind, key);
    }
  }
  if (json.actions) {
    for (const key of Object.keys(json.actions)) {
      const actions = Array.isArray(json.actions[key]) ? json.actions[key] : [json.actions[key]];
      actions.forEach((action, index) => assertAction(action, `$.actions.${key}${actions.length > 1 ? `[${index}]` : ''}`, [key]));
    }
  }
  if (json.guards) {
    for (const key of Object.keys(json.guards)) {
      assertCondition(json.guards[key].when, `$.guards.${key}.when`, [key]);
    }
  }
  if (json.delays) {
    for (const key of Object.keys(json.delays)) {
      const delay = json.delays[key];
      assertResolvable(delay && typeof delay === 'object' && 'duration' in delay ? delay.duration : delay, `$.delays.${key}`);
    }
  }
  assertStateNode(json, '$');
  return stateIdRefs;
}

/** @public */
function machineFromJSON(json, sources = {}) {
  // The machine reads its definition at runtime (context, named actions, meta),
  // so it keeps a private copy that later edits to `json` cannot reach.
  json = cloneJSON(json);
  const resolvedSources = mergeSources(json, sources);
  const expressionResolver = createExpressionResolver(json['@exprLang'], resolvedSources);
  const {
    evaluateResolvable,
    resolveValue,
    makeScope,
    getDurationConfig
  } = expressionResolver;
  function resolveCondition(condition, slot, path) {
    if (!condition) return undefined;
    if (isResolvable(condition)) {
      return args => !!evaluateResolvable(condition, slot, makeScope(args), path);
    }
    if (condition.type === '@xstate.not') {
      // The inner guard can be a named guard from `guards` or an expression.
      const guard = resolveCondition(condition.params?.guard, slot, `${path}.params.guard`);
      return args => !guard?.(args);
    }
    if (condition.type === '@xstate.stateIn') {
      return args => {
        const params = resolveValue(condition.params, slot, makeScope(args), `${path}.params`);
        const stateId = params?.stateId;
        // Same check as `snapshot.matches('#id')`.
        return typeof stateId === 'string' && !!args._snapshot?.matches(`#${stateId.replace(/^#/, '')}`);
      };
    }
    return args => {
      const params = resolveValue(condition.params, slot, makeScope(args), `${path}.params`);
      const declarativeGuard = json.guards?.[condition.type];
      if (declarativeGuard) {
        const guard = resolveCondition(declarativeGuard.when, 'guard', `$.guards.${condition.type}.when`);
        return !!guard?.({
          ...args,
          params
        });
      }
      const guardImpl = args.guards?.[condition.type];
      if (!guardImpl) {
        throw new Error(getMissingGuardMessage(condition.type, args.guards ?? {}));
      }
      return guardImpl(args, params);
    };
  }
  function getMissingGuardMessage(type, guards) {
    return `Guard '${type}' is not implemented in ${json.id ? `machine '${json.id}'` : 'the machine'}. Available guards: ${Object.keys(guards).map(key => `'${key}'`).join(', ') || '(none)'}.`;
  }
  function makeChoiceConfig(choice, path) {
    if (!choice) return undefined;
    if (isResolvable(choice)) {
      return args => evaluateResolvable(choice, 'choice', makeScope(args), path);
    }
    validateChoiceConfig(choice, path);
    return args => {
      for (let index = 0; index < choice.length; index++) {
        const branch = choice[index];
        const guard = resolveCondition(branch.when, 'choice', `${path}[${index}].when`);
        if (!guard || guard(args)) {
          return {
            target: branch.target,
            context: branch.context ? resolveValue(branch.context, 'transitionContext', makeScope(args), `${path}[${index}].context`) : undefined,
            input: branch.input !== undefined ? resolveValue(branch.input, 'input', makeScope(args), `${path}[${index}].input`) : undefined,
            description: branch.description,
            reenter: branch.reenter,
            meta: branch.meta
          };
        }
      }
      throw new Error(`Choice state at ${path} did not match any branch.`);
    };
  }
  function resolveRouteConfig(route, path) {
    if (!route || typeof route === 'function') return route;
    if (isResolvable(route)) {
      return args => evaluateResolvable(route, 'transition', makeScope(args), path);
    }
    const {
      guard,
      ...routeConfig
    } = route;
    if (!guard) return routeConfig;
    const resolvedGuard = resolveCondition({
      type: guard
    }, 'guard', path);
    return args => resolvedGuard(args) ? routeConfig : undefined;
  }
  function executeActions(actions, x, enq, path, stack = []) {
    let context;
    // Each action reads the context written by the actions before it.
    const current = () => context ? {
      ...x,
      context: {
        ...x.context,
        ...context
      }
    } : x;
    for (let index = 0; index < actions.length; index++) {
      const action = actions[index];
      const actionPath = `${path}[${index}]`;
      if (isResolvable(action)) {
        const result = evaluateResolvable(action, 'action', makeScope(current(), {
          params: x.params,
          enq
        }), actionPath);
        if (result && typeof result === 'object' && 'context' in result && result.context) {
          context ??= {};
          Object.assign(context, result.context);
        }
        continue;
      }
      if (isBuiltInActionJSON(action)) {
        switch (action.type) {
          case '@xstate.raise':
            enq.raise(resolveValue(action.event, 'actionParams', makeScope(current(), {
              params: x.params
            }), `${actionPath}.event`), {
              id: action.id,
              delay: action.delay
            });
            break;
          case '@xstate.cancel':
            enq.cancel(action.id);
            break;
          case '@xstate.log':
            enq.log(...action.args);
            break;
          case '@xstate.emit':
            enq.emit(resolveValue(action.event, 'actionParams', makeScope(current(), {
              params: x.params
            }), `${actionPath}.event`));
            break;
          case '@xstate.assign':
            context ??= {};
            Object.assign(context, resolveValue(action.context, 'transitionContext', makeScope(current(), {
              params: x.params
            }), `${actionPath}.context`));
            break;
        }
        continue;
      }
      const params = resolveValue(action.params, 'actionParams', makeScope(current(), {
        params: x.params
      }), `${actionPath}.params`);
      const definition = json.actions?.[action.type];
      if (!definition) {
        enq(x.actions[action.type], params);
        continue;
      }
      if (stack.includes(action.type)) {
        throw new Error(`Circular action reference: ${stack.concat(action.type).join(' -> ')}`);
      }
      const definitions = Array.isArray(definition) ? definition : [definition];
      const result = executeActions(definitions, {
        ...x,
        context: {
          ...x.context,
          ...context
        },
        params
      }, enq, `${actionPath}.actions.${action.type}`, stack.concat(action.type));
      if (result.context) {
        context ??= {};
        Object.assign(context, result.context);
      }
    }
    return {
      context
    };
  }
  function iterActions(actions, path) {
    const actionArray = toActionArray(actions);
    return (x, enq) => executeActions(actionArray, x, enq, path);
  }
  function getTransitionConfig(transition, path) {
    const transitions = Array.isArray(transition) ? transition : [transition];
    return transitions.map((item, index) => {
      const transitionPath = Array.isArray(transition) ? `${path}[${index}]` : path;
      if (isResolvable(item)) {
        return (x, enq) => evaluateResolvable(item, 'transition', makeScope(x, {
          enq
        }), transitionPath);
      }
      if (item.reject !== undefined) {
        return {
          description: item.description,
          meta: item.meta,
          matches: item.matches,
          guard: resolveCondition(item.guard, 'guard', `${transitionPath}.guard`),
          to: x => reject(resolveValue(item.reject, 'transition', makeScope(x), `${transitionPath}.reject`))
        };
      }
      const context = item.context ? x => resolveValue(item.context, 'transitionContext', makeScope(x), `${transitionPath}.context`) : undefined;
      const input = item.input !== undefined ? x => resolveValue(item.input, 'input', makeScope(x), `${transitionPath}.input`) : undefined;
      const dynamic = !!context || !!item.actions?.length;
      return {
        matches: item.matches,
        target: dynamic ? undefined : item.target,
        to: dynamic ? (x, enq) => {
          const resolvedContext = context?.(x);
          const actionContext = item.actions?.length ? executeActions(item.actions, resolvedContext ? {
            ...x,
            context: {
              ...x.context,
              ...resolvedContext
            }
          } : x, enq, `${transitionPath}.actions`).context : undefined;
          return {
            target: item.target,
            context: actionContext ? {
              ...resolvedContext,
              ...actionContext
            } : resolvedContext,
            reenter: item.reenter
          };
        } : undefined,
        guard: resolveCondition(item.guard, 'guard', `${transitionPath}.guard`),
        description: item.description,
        reenter: item.reenter,
        meta: item.meta,
        input
      };
    });
  }
  function iterInvokeConfigs(invokes, path) {
    return (Array.isArray(invokes) ? invokes : [invokes]).map((inv, index) => {
      const invokePath = `${path}.invoke${Array.isArray(invokes) ? `[${index}]` : ''}`;
      return {
        src: inv.src,
        id: inv.id,
        registryKey: inv.registryKey,
        input: inv.input !== undefined ? args => resolveValue(inv.input, 'input', makeScope(args), `${invokePath}.input`) : undefined,
        onDone: inv.onDone ? getTransitionConfig(inv.onDone, `${invokePath}.onDone`) : undefined,
        onError: inv.onError ? getTransitionConfig(inv.onError, `${invokePath}.onError`) : undefined,
        onSnapshot: inv.onSnapshot ? getTransitionConfig(inv.onSnapshot, `${invokePath}.onSnapshot`) : undefined,
        timeout: getDurationConfig(inv.timeout, `${invokePath}.timeout`),
        onTimeout: inv.onTimeout ? getTransitionConfig(inv.onTimeout, `${invokePath}.onTimeout`) : undefined
      };
    });
  }
  function iterNode(node, path) {
    return {
      id: node.id,
      initial: node.initial,
      type: node.type,
      history: node.history,
      target: node.target,
      description: node.description,
      tags: node.tags,
      input: node.input,
      timeout: getDurationConfig(node.timeout, `${path}.timeout`),
      states: node.states ? Object.fromEntries(Object.entries(node.states).map(([key, value]) => [key, iterNode(value, `${path}.states.${key}`)])) : undefined,
      on: node.on ? Object.fromEntries(Object.entries(node.on).map(([key, value]) => [key, getTransitionConfig(value, `${path}.on.${key}`)])) : undefined,
      always: node.always ? getTransitionConfig(node.always, `${path}.always`) : undefined,
      onError: node.onError ? getTransitionConfig(node.onError, `${path}.onError`) : undefined,
      choice: makeChoiceConfig(node.choice, `${path}.choice`),
      route: resolveRouteConfig(node.route, `${path}.route`),
      after: node.after ? Object.fromEntries(Object.entries(node.after).map(([key, value]) => [key, getTransitionConfig(value, `${path}.after.${key}`)])) : undefined,
      onTimeout: node.onTimeout ? getTransitionConfig(node.onTimeout, `${path}.onTimeout`) : undefined,
      entry: node.entry ? iterActions(node.entry, `${path}.entry`) : undefined,
      exit: node.exit ? iterActions(node.exit, `${path}.exit`) : undefined,
      invoke: node.invoke ? iterInvokeConfigs(node.invoke, path) : undefined,
      meta: node.meta,
      output: containsResolvable(node.output) ? ({
        context,
        event,
        self,
        input
      }) => resolveValue(node.output, 'output', {
        context,
        event,
        self,
        input
      }, `${path}.output`) : node.output
    };
  }
  if (json.delays) {
    for (const [key, delay] of Object.entries(json.delays)) {
      if (typeof delay === 'number') resolvedSources.delays[key] = delay;else if (typeof delay === 'string') resolvedSources.delays[key] = delayToMs(delay);else if (delay && typeof delay === 'object') {
        resolvedSources.delays[key] = args => delayToMs(resolveValue(delay.duration, 'delay', makeScope(args), `$.delays.${key}.duration`));
      }
    }
  }
  const stateIdRefs = assertMachineJSON(json, resolvedSources, expressionResolver);
  const contextConfig = json.context ? {
    context: args => resolveValue(json.context, 'context', args, '$.context')
  } : {};
  const machine = createMachineFromCompiledConfig({
    ...iterNode(json, '$'),
    ...contextConfig,
    version: json.version,
    ...(sources.schemas && {
      schemas: sources.schemas
    })
  }, sources.validator);
  assertInitialStates(machine.root, '$');
  for (const {
    stateId,
    path
  } of stateIdRefs) {
    if (!machine.idMap.has(stateId.replace(/^#/, ''))) {
      throw new Error(`Unknown state ID "${stateId}" at ${path}`);
    }
  }
  if (json.internalEvents?.length) {
    // Restored on the machine, not the config: the top-level author key is
    // gone, so revived names bypass author config entirely.
    machine.internalEventDescriptors = [...machine.internalEventDescriptors, ...json.internalEvents];
  }
  const provided = machine.provide({
    actions: resolvedSources.actions,
    actors: resolvedSources.actors,
    guards: resolvedSources.guards,
    delays: resolvedSources.delays
  });
  provided._json = json;
  return provided;
}

// `initial` is resolved lazily when a state is first entered. Resolve it at
// load time so a bad reference throws here, with its JSON path.
function assertInitialStates(stateNode, path) {
  if (stateNode.type === 'compound') {
    try {
      void stateNode.initial;
    } catch (err) {
      throw new Error(`Invalid initial state at ${path}.initial: ${err.message}`);
    }
  }
  for (const key of Object.keys(stateNode.states)) {
    assertInitialStates(stateNode.states[key], `${path}.states.${key}`);
  }
}
function isBuiltInActionJSON(action) {
  return !isResolvable(action) && action.type.startsWith('@xstate.');
}

/**
 * A mapper object that defines how to transform a snapshot based on its state.
 * Can be nested to match the state hierarchy of the machine.
 */

/**
 * Maps a machine snapshot to an array of result objects based on active states.
 *
 * Traverses all active state nodes (from atomic/leaf states up to root) and
 * collects results from matching `map` functions in the mapper object. Results
 * are ordered leaf-to-root (most specific state first).
 *
 * @public
 */
function mapState(snapshot, mapper) {
  const results = [];
  const findMapper = (currentMapper, nodePath) => {
    let mapper = currentMapper;
    for (const key of nodePath) {
      if (!mapper?.states) {
        return undefined;
      }
      const states = mapper.states;
      if (!(key in states)) {
        return undefined;
      }
      mapper = states[key];
    }
    return mapper;
  };
  const visited = new Set();
  for (const atomicNode of snapshot.nodes.filter(isAtomicStateNode)) {
    let current = atomicNode;
    while (current && !visited.has(current)) {
      visited.add(current);
      const nodeMapper = findMapper(mapper, current.path);
      if (nodeMapper?.map) {
        results.push({
          stateNode: current,
          result: nodeMapper.map(snapshot)
        });
      }
      current = current.parent;
    }
  }
  return results;
}

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

function isObject(value) {
  return value !== null && typeof value === 'object';
}
function isVersionedStateMachine(entry) {
  return 'transition' in entry && typeof entry.transition === 'function';
}
function getEntrySnapshotSchema(entry) {
  return isVersionedStateMachine(entry) ? snapshotSchema(entry) : entry.snapshotSchema;
}
function getEntryEventSchema(entry) {
  return isVersionedStateMachine(entry) ? historicalEventSchema(entry) : entry.eventSchema;
}
function getSnapshotSource(raw) {
  if (!isObject(raw)) {
    return {};
  }
  if (isObject(raw.machine)) {
    return {
      id: typeof raw.machine.id === 'string' ? raw.machine.id : undefined,
      version: typeof raw.machine.version === 'string' ? raw.machine.version : undefined
    };
  }
  return {};
}
async function validate(schema, value, description) {
  if (!schema) {
    return value;
  }
  const result = await schema['~standard'].validate(value);
  if (result.issues) {
    throw new Error(`Invalid ${description}: ${result.issues[0]?.message}`);
  }
  return result.value;
}
async function finalizeSnapshot(snapshot, target) {
  return await validate(snapshotSchema(target), {
    ...snapshot,
    machine: {
      id: target.id,
      version: target.version
    }
  }, `snapshot for machine '${target.id}' version '${target.version}'`);
}
async function validateEvents(events, _source, schema) {
  return Promise.all(events.map(async (event, index) => {
    const result = await schema['~standard'].validate(event);
    if (result.issues) {
      const message = result.issues[0]?.message;
      if (message?.startsWith('Unknown event ')) {
        throw new Error(message);
      }
      const type = isObject(event) ? event.type : undefined;
      throw new Error(typeof type === 'string' ? `Invalid event '${type}' at index ${index}${message ? `: ${message}` : '.'}` : `Invalid event at index ${index}${message ? `: ${message}` : '.'}`);
    }
    const validated = result.value;
    if (!isObject(validated) || typeof validated.type !== 'string') {
      throw new Error(`Invalid event at index ${index}.`);
    }
    return validated;
  }));
}

/**
 * Creates migration and adaptation utilities for versions of one machine.
 *
 * @public
 */
function machineVersions(entries, options) {
  const byIdentity = new Map();
  const machinesByIdentity = new Map();
  const machineId = entries[0].id;
  for (const entry of entries) {
    if (entry.version === undefined) {
      throw new Error(`Machine '${entry.id}' must define a version.`);
    }
    if (entry.version === '*') {
      throw new Error("Machine version '*' is reserved for wildcard migrations.");
    }
    if (entry.id !== machineId) {
      throw new Error(`Machine '${entry.id}' does not match machine ID '${machineId}'.`);
    }
    const key = `${entry.id}\0${entry.version}`;
    if (byIdentity.has(key)) {
      throw new Error(`Duplicate machine identity '${entry.id}' version '${entry.version}'.`);
    }
    byIdentity.set(key, entry);
    if (isVersionedStateMachine(entry)) {
      machinesByIdentity.set(key, entry);
    }
  }
  if (options?.unversioned !== undefined && !byIdentity.has(`${machineId}\0${options.unversioned}`)) {
    throw new Error(`Unversioned snapshot version '${options.unversioned}' is not retained for machine '${machineId}'.`);
  }
  const parseSnapshot = async raw => {
    if (!isObject(raw)) {
      throw new Error('Persisted snapshot is missing machine identity.');
    }
    let id;
    let version;
    if (isObject(raw.machine)) {
      ({
        id,
        version
      } = raw.machine);
      if (typeof id !== 'string' || typeof version !== 'string') {
        throw new Error('Persisted snapshot has an invalid machine identity.');
      }
    } else if (typeof raw.version === 'string') {
      id = machineId;
      version = raw.version;
    } else if (raw.version === undefined && options?.unversioned !== undefined) {
      id = machineId;
      version = options.unversioned;
    } else {
      throw new Error('Persisted snapshot is missing machine identity.');
    }
    if (raw.version !== undefined && typeof raw.version !== 'string') {
      throw new Error('Persisted snapshot has an invalid version.');
    }
    if (raw.version !== undefined && raw.version !== version) {
      throw new Error(`Persisted snapshot version '${raw.version}' conflicts with machine version '${version}'.`);
    }
    const source = byIdentity.get(`${id}\0${version}`);
    if (!source) {
      throw new Error(`Unknown machine identity '${id}' version '${version}'.`);
    }
    const sourceSnapshotSchema = getEntrySnapshotSchema(source);
    if (!sourceSnapshotSchema) {
      throw new Error(`Machine version '${version}' does not define a snapshot schema.`);
    }
    const snapshot = await validate(sourceSnapshotSchema, raw, `snapshot for machine '${id}' version '${version}'`);
    return {
      source,
      ...(isVersionedStateMachine(source) && {
        machine: source
      }),
      snapshot: {
        ...snapshot,
        machine: {
          id,
          version
        }
      }
    };
  };
  return {
    parseSnapshot,
    async adaptEvents(events, adaptationOptions) {
      const target = machinesByIdentity.get(`${machineId}\0${adaptationOptions.to}`);
      if (!target) {
        throw new Error(`Target version '${adaptationOptions.to}' is not backed by a machine for '${machineId}'.`);
      }
      const sourceId = adaptationOptions.from.id ?? machineId;
      const source = byIdentity.get(`${sourceId}\0${adaptationOptions.from.version}`);
      let sourceError;
      let sourceValidationFailed = false;
      const sourceEventSchema = source && getEntryEventSchema(source);
      const hasTypedSource = !!source && !!sourceEventSchema;
      if (source && sourceEventSchema) {
        let sourceEvents;
        try {
          sourceEvents = await validateEvents(events, source, sourceEventSchema);
        } catch (error) {
          sourceError = error;
          sourceValidationFailed = true;
        }
        if (sourceEvents) {
          if (source === target) {
            return sourceEvents;
          }
          const adapter = adaptationOptions.adapters[source.version];
          if (adapter) {
            return validateEvents(await adapter(sourceEvents), target, historicalEventSchema(target));
          }
        }
      }
      const wildcardAdapter = adaptationOptions.adapters['*'];
      if (wildcardAdapter) {
        return validateEvents(await wildcardAdapter(events, adaptationOptions.from), target, historicalEventSchema(target));
      }
      if (hasTypedSource) {
        if (sourceValidationFailed) {
          throw sourceError instanceof Error ? sourceError : new Error(`Unable to validate event history for machine '${source.id}' version '${source.version}'.`, {
            cause: sourceError
          });
        }
        throw new Error(`No event adapter from version '${source.version}' to '${target.version}' for machine '${target.id}'.`);
      }
      if (source) {
        throw new Error(`Machine version '${source.version}' does not define an event schema; only the '*' adapter can handle its event history.`);
      }
      throw new Error(`Unknown event history source '${sourceId}' version '${adaptationOptions.from.version}'.`);
    },
    async migrateSnapshot(raw, migrationOptions) {
      const target = machinesByIdentity.get(`${machineId}\0${migrationOptions.to}`);
      if (!target) {
        throw new Error(`Target version '${migrationOptions.to}' is not backed by a machine for '${machineId}'.`);
      }
      let source;
      let parseError;
      try {
        source = await parseSnapshot(raw);
      } catch (error) {
        parseError = error;
      }
      if (source) {
        if (source.source.version === target.version) {
          return finalizeSnapshot(source.snapshot, target);
        }
        const exactMigration = migrationOptions.migrations[source.source.version];
        if (exactMigration) {
          return finalizeSnapshot(await exactMigration(source.snapshot), target);
        }
      }
      const wildcardMigration = migrationOptions.migrations['*'];
      if (!wildcardMigration) {
        if (source) {
          throw new Error(`No snapshot migration from version '${source.source.version}' to '${target.version}' for machine '${target.id}'.`);
        }
        throw parseError;
      }
      const snapshot = await wildcardMigration(raw, getSnapshotSource(raw));
      return finalizeSnapshot(snapshot, target);
    }
  };
}

/**
 * Switches a running machine actor to another version of its machine, for
 * development hot reloading. The live snapshot is carried over in memory and
 * never serialized, so context may hold values that `getPersistedSnapshot()`
 * cannot represent (DOM nodes, cycles).
 *
 * Children whose logic is unchanged by identity keep running; other children
 * are stopped and restarted from the new machine's logic. Returns `false`,
 * leaving the actor unchanged, when the actor is not a running machine actor
 * with the same machine id, a state or history id does not exist on the new
 * machine, a child's logic cannot be resolved statically, context or a pending
 * timer references a child that would restart, or the new machine's validator
 * rejects the snapshot.
 *
 * @experimental Used by framework integrations; not part of the stable API.
 */
function hotSwapActorLogic(actorRef, machine) {
  const actor = actorRef;
  const snapshot = actor.getSnapshot();
  if (actor._processingStatus !== ProcessingStatus.Running || snapshot.status !== 'active' || snapshot.machine?.id !== machine.id) {
    return false;
  }
  let nodes;
  const historyValue = {};
  try {
    // Throws when a state in the value no longer exists.
    nodes = [...getAllStateNodes(getStateNodes(machine.root, snapshot.value))];
    for (const [key, items] of Object.entries(snapshot.historyValue ?? {})) {
      if (machine.getStateNodeById(key).type !== 'history') {
        return false;
      }
      historyValue[key] = items.map(item => machine.getStateNodeById(item.id));
    }
  } catch {
    return false;
  }
  const children = {};
  const restarts = [];
  for (const [childId, child] of Object.entries(snapshot.children)) {
    if (!child) {
      continue;
    }
    const invoked = typeof child.src !== 'string' && child._invoked === true && snapshot.nodes.some(node => node.invoke.some(definition => definition.id === childId));
    if (typeof child.src !== 'string' && !invoked) {
      // Inline spawned logic and remote handles: nothing to resolve against.
      children[childId] = child;
      continue;
    }
    let logic;
    try {
      logic = typeof child.src === 'string' ? machine.sources.actors[child.src] : resolveInvokedActorLogic(machine, nodes, childId);
    } catch {
      // The invoking state or its invoke entry no longer exists.
    }
    // Missing, or a dynamic `src` function: start a fresh actor instead.
    if (!logic || typeof logic === 'function') {
      return false;
    }
    if (logic === child.logic) {
      children[childId] = child;
    } else {
      restarts.push([childId, child, logic]);
    }
  }

  // Context is user-owned and timers were scheduled against the old refs, so
  // neither can be rebound to a restarted child.
  const restarting = new Set(restarts.map(([, child]) => child));
  if (restarting.size && ((snapshot.timers ?? []).some(timer => restarting.has(timer.target)) || holdsActorRef(snapshot.context, restarting))) {
    return false;
  }

  // `value` is left for `createMachineSnapshot` to derive from the nodes: an
  // active atomic state may have gained substates whose initial states are
  // now active too.
  const buildSnapshot = () => createMachineSnapshot({
    ...snapshot,
    _nodes: nodes,
    value: undefined,
    children,
    historyValue
  }, machine);
  if (machine.validator?.check({
    kind: 'result',
    logic: machine,
    snapshot: buildSnapshot(),
    effects: []
  })) {
    return false;
  }

  // Install replacements in the committed snapshot before starting them: a
  // child that emits while starting is matched against the parent's current
  // children, and the old refs would reject it as stale.
  for (const [childId, child, logic] of restarts) {
    actor._stopChild(child);
    children[childId] = actor.system.createActorRef(logic, {
      id: childId,
      parent: actor,
      syncSnapshot: child._syncSnapshot,
      src: typeof child.src === 'string' ? child.src : undefined,
      registryKey: child.registryKey,
      input: child.options?.input
    });
    children[childId]._invoked = child._invoked;
  }
  if (actor.src === actor.logic) {
    actor.src = machine;
  }
  actor.logic = machine;
  const next = buildSnapshot();
  actor._setSnapshot(next);
  actor._next(next);
  for (const [childId] of restarts) {
    children[childId].start();
  }
  return true;
}

/**
 * Whether `value` holds any of `refs`, searching plain objects, arrays, maps
 * and sets. Actor refs, class instances and host objects (DOM nodes) are not
 * searched into.
 */
function holdsActorRef(value, refs, visited = new Set()) {
  if (!value || typeof value !== 'object' || visited.has(value)) {
    return false;
  }
  visited.add(value);
  if (isActorRefLike(value)) {
    return refs.has(value);
  }
  const proto = Object.getPrototypeOf(value);
  const items = value instanceof Map || value instanceof Set ? [...value.values()] : Array.isArray(value) || proto === Object.prototype || proto === null ? Object.values(value) : [];
  return items.some(item => holdsActorRef(item, refs, visited));
}

/** @public */

/**
 * `setup()` has no `internalEvents` option. Typing the key as this message
 * makes the compiler print the replacement rather than accepting dead
 * configuration.
 */

/**
 * Contextual types for guard/delay source maps passed to `setup()`, derived
 * from the same call's `schemas` (context/events). These intersect the
 * inferred source-map type parameters so inline functions get typed args
 * without hand-annotating.
 */

/**
 * Contextual companion for the whole-config `setup()` overload: gives inline
 * `guards`/`delays` functions typed args from the config's own `schemas`.
 */

/**
 * Mirrors the runtime `mergeSchemas`: scalar schema keys (`context`, `input`,
 * ...) are overridden whole, while map-valued keys (`events`, `emitted`,
 * `children`, `actions`, `guards`) are merged entry-by-entry with extension
 * entries winning, so base-declared entries stay visible to extension sources.
 */

/** @public */

// Only constrains `schemas`, recursing into `states`, and never returns the
// state configs themselves: `createMachine` intersects this type with the
// config it is inferring, so a copy of the config would duplicate every
// transition type. Each state is checked on its own, so a state without
// `schemas` (such as `{ on: ... }`) doesn't affect its siblings.

// TypeScript checks named properties against each other but does not check
// index signatures against optional named properties.

// A source that reuses a base name replaces it at runtime, so it must
// satisfy the base contract, the same rule `machine.provide(...)` applies.

/** @public */

/** @public */

/** @public */

// Callbacks see merged schemas, while the config declares only its own entries.

/** @experimental Type-level plumbing for context retained by sibling-relative targets. */

// Named, like `RootContextMarker`, so declaration emit can reference these
// markers instead of expanding their private unique-symbol keys into exported
// types. They are split one key apiece because the conditional types below
// match on a single key at a time, and those conditionals are emitted too.
/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @public Referenced by emitted declarations of strict transition targets. */

/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @public Referenced by emitted declarations of strict transition targets. */

/** @experimental Type-level plumbing referenced by emitted declarations of strict transition targets; not for direct use. */

/** @public Referenced by emitted declarations of strict transition targets. */

// `#id` names a state by its whole id; it is never followed by a path.

/**
 * The sibling state schemas of a dotted path: the children of the path's
 * parent. A bare transition target resolves relative to the parent, so the
 * valid targets for a path's config are its siblings. For a dotless (top-level)
 * path the siblings are the root states.
 */

/** Union of every addressable dotted path into a setup states tree */

/**
 * Shared body of both `createStateConfig` overloads: the
 * `StateNodeConfigWithNestedInput` instantiation whose only varying parts are
 * the leading sibling-schemas and state-schema arguments.
 */

// Without internal events this must be `SetupPublicEvents` itself, not a union
// with `never`: such a union has the same members but is a different type, so
// the config types computed from it are not shared with the ones computed from
// `SetupPublicEvents`. With a validator, `setup().createMachine()` sees both
// copies of each state's config, and TypeScript multiplies their unions out
// (invoke sources per registered actor, targets per state contract).

/**
 * Whether an output schema was declared, either in `setup({ schemas })` or in
 * the machine config's own `schemas.output`. A declared schema is always
 * authoritative for the machine's output type.
 */

/**
 * Whether a state is final, per the authored config or the setup-declared
 * state contract.
 */

/**
 * The union of output types across the config's top-level final states, or
 * `never` when it has none. A setup-declared per-state `schemas.output` wins
 * over the state's inline `schemas.output`, which wins over the state's
 * `output` mapper; a final state with none of these contributes `undefined`.
 */

/**
 * The machine's output type. A declared output schema wins; otherwise the type
 * is inferred from the config's `output` property (a mapper's return type, or
 * the static value's type), falling back to the union of top-level
 * final-state output types.
 */

/** Extracts input type from a state schema */

/** Extracts the completion output type from a state schema. */

// Keep this marker named so declaration emit can reference it without expanding
// the private unique-symbol key into exported machine config types.
/** @experimental Type-level plumbing referenced by emitted declarations of narrowed state contexts; not for direct use. */

// Exported for the same reason as `RootContextMarker`: this is the context type
// a narrowed state's transition receives, so it appears in the emitted
// declarations of any machine that declares per-state `context`.
/** @public Referenced by emitted declarations of narrowed state contexts. */

/**
 * The runtime applies one transition input to every target in a target set.
 * Keep the array's input correlated to its literal targets by requiring the
 * intersection of their direct input types. Widened string arrays remain
 * permissive for compatibility.
 */

/**
 * Converts SetupStateSchema to StateSchema with input types included. This
 * allows getInputs() to be strongly typed.
 */

/** Converts the root setup states config to a StateSchema. */

/** Adds setup-declared topology to authored config for structural validation. */

// Keep inline invoke logic visible to consumers such as @xstate/effect while
// excluding contextual callback types from the emitted state schema.

// Do not use Pick<T, K>: declaration emit embeds the entire inferred T in it.

/** Machine config without setup-declared state contracts. */

/** Machine config with typed state input */

/** States config type that provides typed input for known states */

/** State node config that recursively applies typed input for nested states */

// Lifecycle handlers are checked by createInvoke, then hidden from the outer
// invoke union so they do not add competing contextual call signatures for raw
// registered sources. The phantom scope lets an inline call infer its state's
// context, input and target schemas from its expected result type.

/** @public Type-only scope carried by setup-created invoke configs. */

// Outer validators need authored targets and resolved input/context patches.
// Retaining callback arguments here can expose private actor-ref markers in
// consumer declarations, so keep their result data only.

// Check the authored id/ref as well as the contextual scope. This also checks
// hoisted helper results, whose scope cannot inherit machine-local children.

/** @public An invoke config whose callbacks are checked against its source logic. */

/** @public An inline async invoke whose schemas and function determine its actor types. */

/**
 * v5 keys that transition objects no longer have. Typing each one as a message
 * makes the compiler print the replacement instead of accepting config that
 * the runtime rejects.
 */

/** Initial transition with typed input based on target state */

/**
 * Return type of setup()
 *
 * @public
 */

/** @public */

/**
 * Sets up a state machine with state input schemas and other configuration.
 *
 * @example
 *
 * ```ts
 * import { setup } from 'xstate';
 * import z from 'zod';
 *
 * const s = setup({
 *   states: {
 *     loading: {
 *       schemas: {
 *         input: z.object({
 *           userId: z.string()
 *         })
 *       }
 *     }
 *   }
 * });
 *
 * const machine = s.createMachine({
 *   initial: {
 *     target: 'loading',
 *     input: { userId: '123' }
 *   },
 *   states: {
 *     loading: {
 *       entry: ({ input }) => {
 *         console.log(input.userId);
 *       }
 *     }
 *   }
 * });
 * ```
 * @public
 */
const setup = function setupImplementation(config = {}) {
  diagnoseSetupConfig(config);
  const {
    validator,
    states = {},
    schemas,
    actions,
    actors,
    guards,
    delays
  } = config;
  return {
    extend(extension) {
      return setup(mergeSetupConfigs(config, extension));
    },
    createMachine(machineConfig, ...rest) {
      if (rest[0] !== undefined) {
        throw new Error('createMachine(config) takes one argument; the second argument (implementations) was removed. Declare implementations in setup({ actions, guards, actors, delays }), or pass them to machine.provide({ ... }).' );
      }
      const configSchemas = machineConfig.schemas;
      const mergedSchemas = mergeSchemas(configSchemas, schemas);
      const mergedStates = mergeStateSchemas(machineConfig.states, states);
      const mergedActions = mergeMaps(actions, machineConfig.actions);
      const mergedActors = mergeMaps(actors, machineConfig.actors);
      const mergedGuards = mergeMaps(guards, machineConfig.guards);
      const mergedDelays = mergeMaps(delays, machineConfig.delays);
      const config = {
        ...machineConfig,
        ...(mergedSchemas ? {
          schemas: mergedSchemas
        } : undefined),
        ...(mergedStates ? {
          states: mergedStates
        } : undefined),
        ...(mergedActions ? {
          actions: mergedActions
        } : undefined),
        ...(mergedActors ? {
          actors: mergedActors
        } : undefined),
        ...(mergedGuards ? {
          guards: mergedGuards
        } : undefined),
        ...(mergedDelays ? {
          delays: mergedDelays
        } : undefined)
      };
      diagnoseAuthorConfig(config);
      return new StateMachine(config, undefined, validator);
    },
    createInvoke(invokeConfig, ..._check) {
      return typeof invokeConfig.src === 'function' ? {
        ...invokeConfig,
        src: createAsyncLogic({
          schemas: invokeConfig.schemas,
          run: invokeConfig.src
        })
      } : invokeConfig;
    },
    createStateConfig(...args) {
      return args.length > 1 ? args[1] : args[0];
    },
    states,
    schemas: schemas ?? {}
  };
};
/** @public */
function createSystem(config = {}) {
  const runtimeRef = {
    initialize: () => flushObservers()
  };
  const pending = new Set();
  const flushObservers = () => {
    const runtime = runtimeRef.current;
    if (!runtime) {
      return;
    }
    for (const entry of pending) {
      const subscription = entry.subscribe(runtime);
      if (pending.delete(entry)) {
        entry.subscription = subscription;
      } else {
        subscription.unsubscribe();
      }
    }
  };

  // Subscribes now if the system exists; otherwise once the first actor
  // creates it.
  const subscribeToSystem = subscribe => {
    const runtime = runtimeRef.current;
    if (runtime) {
      return subscribe(runtime);
    }
    const entry = {
      subscribe
    };
    pending.add(entry);
    return {
      unsubscribe() {
        pending.delete(entry);
        entry.subscription?.unsubscribe();
      }
    };
  };
  if (config.onEmitted) {
    const listener = config.onEmitted;
    subscribeToSystem(system => system.onEmitted(listener));
  }
  return {
    createActor(logic, ...[options]) {
      const actor = createActor(logic, {
        ...options,
        _systemRef: runtimeRef
      });
      return actor;
    },
    get(key) {
      return runtimeRef.current?.get(key);
    },
    getAll() {
      return runtimeRef.current?.getAll() ?? {};
    },
    inspect(observer) {
      return subscribeToSystem(system => system.inspect(observer));
    },
    onEmitted(listener) {
      return subscribeToSystem(system => system.onEmitted(listener));
    },
    onRejectedEvent(listener) {
      return subscribeToSystem(system => system.onRejectedEvent(listener));
    },
    setup: setup
  };
}
function mergeMaps(left, right) {
  return left || right ? {
    ...left,
    ...right
  } : undefined;
}
function mergeSetupStateSchemas(left, right) {
  if (!left && !right) {
    return undefined;
  }
  if (!left) {
    return right;
  }
  if (!right) {
    return left;
  }
  return Object.fromEntries(Array.from(new Set([...Object.keys(left), ...Object.keys(right)])).map(key => {
    const leftState = left[key];
    const rightState = right[key];
    if (!leftState) {
      return [key, rightState];
    }
    if (!rightState) {
      return [key, leftState];
    }
    const schemas = mergeSchemas(leftState.schemas, rightState.schemas);
    const states = mergeSetupStateSchemas(leftState.states, rightState.states);
    return [key, {
      ...leftState,
      ...rightState,
      ...(schemas ? {
        schemas
      } : undefined),
      ...(states ? {
        states
      } : undefined)
    }];
  }));
}
function mergeSchemas(left, right) {
  if (!left && !right) {
    return undefined;
  }
  return {
    ...left,
    ...right,
    events: mergeMaps(left?.events, right?.events),
    internalEvents: mergeMaps(left?.internalEvents, right?.internalEvents),
    actions: mergeMaps(left?.actions, right?.actions),
    guards: mergeMaps(left?.guards, right?.guards),
    emitted: mergeMaps(left?.emitted, right?.emitted),
    rejections: mergeMaps(left?.rejections, right?.rejections),
    children: mergeMaps(left?.children, right?.children)
  };
}

/**
 * Setup schemas win over inline config schemas (same precedence as root
 * `mergeSchemas`); setup states with no matching config state are skipped.
 */
function mergeStateSchemas(configStates, setupStates) {
  if (!configStates || !setupStates) {
    return configStates;
  }
  return Object.fromEntries(Object.entries(configStates).map(([key, configState]) => {
    const setupState = setupStates[key];
    if (!setupState) {
      return [key, configState];
    }
    const schemas = mergeMaps(configState.schemas, setupState.schemas);
    const states = mergeStateSchemas(configState.states, setupState.states);
    const structuralFields = ['type', 'id', 'initial', 'history', 'target', 'route'];
    const structural = Object.fromEntries(structuralFields.flatMap(field => configState[field] === undefined && setupState[field] !== undefined ? [[field, setupState[field]]] : []));
    return [key, {
      ...configState,
      ...structural,
      ...(schemas ? {
        schemas
      } : undefined),
      ...(states ? {
        states
      } : undefined)
    }];
  }));
}
function mergeSetupConfigs(base, extension) {
  return {
    ...base,
    ...extension,
    schemas: mergeSchemas(base.schemas, extension.schemas),
    states: mergeSetupStateSchemas(base.states, extension.states),
    actions: mergeMaps(base.actions, extension.actions),
    actors: mergeMaps(base.actors, extension.actors),
    guards: mergeMaps(base.guards, extension.guards),
    delays: mergeMaps(base.delays, extension.delays)
  };
}

/** An ordered queue whose entries can be removed without retaining cancelled work. @internal */
class IndexedHeap {
  constructor(before) {
    this.before = before;
    this.entries = [];
    this.indices = new Map();
  }
  push(entry) {
    this.entries.push(entry);
    this.up(this.entries.length - 1, entry);
  }
  peek() {
    return this.entries[0];
  }
  pop() {
    const first = this.peek();
    if (first) this.remove(first);
    return first;
  }
  remove(entry) {
    const index = this.indices.get(entry);
    if (index === undefined) return;
    const last = this.entries.pop();
    this.indices.delete(entry);
    if (index === this.entries.length) return;
    if (index > 0 && this.before(last, this.entries[index - 1 >> 1])) {
      this.up(index, last);
    } else {
      this.down(index, last);
    }
  }
  up(index, entry) {
    while (index > 0) {
      const parent = index - 1 >> 1;
      if (!this.before(entry, this.entries[parent])) break;
      this.place(index, this.entries[parent]);
      index = parent;
    }
    this.place(index, entry);
  }
  down(index, entry) {
    while (index * 2 + 1 < this.entries.length) {
      let child = index * 2 + 1;
      if (child + 1 < this.entries.length && this.before(this.entries[child + 1], this.entries[child])) child++;
      if (!this.before(this.entries[child], entry)) break;
      this.place(index, this.entries[child]);
      index = child;
    }
    this.place(index, entry);
  }
  place(index, entry) {
    this.entries[index] = entry;
    this.indices.set(entry, index);
  }
}

/** @public */
// oxlint-disable-next-line typescript/no-unsafe-declaration-merging

class SimulatedClock {
  constructor() {
    this.timeouts = new Map();
    this.deadlines = new IndexedHeap((a, b) => {
      const aTime = a.start + a.timeout;
      const bTime = b.start + b.timeout;
      return aTime < bTime || aTime === bTime && a.id < b.id;
    });
    this._now = 0;
    this._id = 0;
    this._flushing = false;
  }
  now() {
    return this._now;
  }
  getId() {
    return this._id++;
  }
  setTimeout(fn, timeout) {
    if (!Number.isFinite(timeout)) throw new Error('Timer delay must be finite');
    const id = this.getId();
    const timer = {
      id,
      start: this.now(),
      timeout: Math.max(0, timeout),
      fn
    };
    this.timeouts.set(id, timer);
    this.deadlines.push(timer);
    return id;
  }
  clearTimeout(id) {
    const timer = this.timeouts.get(id);
    if (timer) this.deadlines.remove(timer);
    this.timeouts.delete(id);
  }
  set(time) {
    if (!Number.isFinite(time) || this._now > time) {
      throw new Error('Clock time must be finite; unable to travel back in time');
    }
    if (this._flushing) throw new Error('Cannot advance a clock during a timer callback');
    this.flushTimeouts(time);
  }
  flushTimeouts(destination) {
    this._flushing = true;
    try {
      let count = 0;
      while (true) {
        const next = this.deadlines.peek();
        if (!next || next.start + next.timeout > destination) break;
        if (++count > 10_000) throw new Error('Clock exceeded 10,000 timer callbacks; check for a zero-delay loop');
        this.deadlines.pop();
        this._now = Math.max(this._now, next.start + next.timeout);
        this.timeouts.delete(next.id);
        next.fn.call(null);
      }
      this._now = destination;
    } finally {
      this._flushing = false;
    }
  }
  increment(ms) {
    this.set(this._now + ms);
  }
}

/** Immutable definitions for a pure actor system. @experimental */

/** An actor identity, without a live actor or runtime. @experimental */

/** Actor state and topology in a system snapshot. @experimental */

/** An accepted message waiting for a completed actor macrostep. @experimental */

/** Absolute deadlines in the system's virtual time domain. @experimental */

/** External work as data. Interpret it outside the pure reducer. @experimental */

/** Acknowledges external work, optionally delivering its result to its owner. @experimental */

/** Complete immutable system state; no running actors are retained. @experimental */

/** Options for initializing an immutable system snapshot. @experimental */

// Private identity of a pending system timer: its source incarnation and its
// logical timer key (or, for a directly delivered event, the event type).
function systemTimerKey(source, event) {
  const key = event.type === 'xstate.timer' ? readTimerKey(event) : undefined;
  return JSON.stringify([source['@actor'], source.incarnation, key ? serializeTimerKey(key) : event.type]);
}
function isLogicalTimerPending(snapshot, key) {
  return (snapshot.timers ?? []).some(timer => matchesTimerKey(timer, key));
}
function isReference(value) {
  return !!value && typeof value['@actor'] === 'string' && typeof value.incarnation === 'string';
}
function isHandle(value) {
  return !!value && typeof value.address === 'string' && typeof value.getSnapshot === 'function';
}
const systemActorHandle = Symbol('xstate.systemActorHandle');
const systemLogger = () => {};

/** Converts runtime-shaped, reduction-local capabilities to snapshot data. */
function encode(value, seen = new Set(), mappers) {
  if (typeof value === 'function' && mappers?.has(value)) return {
    '@systemMapper': mappers.get(value)
  };
  if (isHandle(value)) {
    if (!value[systemActorHandle]) throw new Error('Live actors cannot be stored in a pure system snapshot.');
    return {
      '@actor': value.address,
      incarnation: value.sessionId
    };
  }
  if (!value || typeof value !== 'object') {
    if (typeof value === 'function' || typeof value === 'symbol' || typeof value === 'bigint' || typeof value === 'number' && !Number.isFinite(value)) throw new Error('System snapshots require data, not executable capabilities.');
    return value;
  }
  if (seen.has(value)) throw new Error('System snapshots cannot contain cyclic data.');
  seen.add(value);
  let result;
  if (value.machine && typeof value.machine.transition === 'function' && typeof value.id === 'string' && Array.isArray(value.path)) {
    result = {
      '@stateNode': value.id
    };
  } else if (value instanceof Error) {
    result = {
      '@error': value.name,
      message: value.message
    };
  } else if (Array.isArray(value)) {
    result = value.map(item => encode(item, seen, mappers));
  } else {
    if (Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null) {
      throw new Error('System snapshot values must be plain data.');
    }
    result = Object.fromEntries(Object.entries(value).map(([key, item]) => [key, encode(item, seen, mappers)]));
  }
  seen.delete(value);
  return result;
}
function snapshotData(snapshot, mappers) {
  if (!isMachineSnapshot(snapshot)) return encode(snapshot, new Set(), mappers);
  const {
    machine,
    nodes,
    tags,
    matches,
    can,
    check,
    hasTag,
    getMeta,
    getInputs,
    toJSON,
    // Stores such as Convex reject `_`-prefixed field names.
    _stateInputs: stateInputs,
    _nextTimerId: nextTimerId,
    _nextTimerOccurrence: nextTimerOccurrence,
    _nextActorIds: nextActorIds,
    ...data
  } = snapshot;
  return encode({
    ...data,
    stateInputs,
    nextTimerId,
    ...(nextTimerOccurrence > 0 && {
      nextTimerOccurrence
    }),
    nextActorIds,
    nodeIds: nodes.map(node => node.id)
  }, new Set(), mappers);
}
function definitions(systemLogic) {
  const result = new Map();
  const visited = new Set();
  function add(key, logic) {
    result.set(key, logic);
    if (visited.has(logic)) return;
    visited.add(logic);
    const machine = logic;
    for (const [name, child] of Object.entries(machine.sources?.actors ?? {})) {
      add(`${key}/actors/${encodeAddressSegment(name)}`, child);
    }
    function visit(node) {
      for (const invoke of node.invoke ?? []) {
        if (typeof invoke.logic === 'object') add(`${key}/invoke/${encodeAddressSegment(node.id)}/${encodeAddressSegment(invoke.id)}`, invoke.logic);
      }
      for (const child of Object.values(node.states ?? {})) visit(child);
    }
    if (machine.root) visit(machine.root);
  }
  add('root', systemLogic.root);
  for (const [key, logic] of Object.entries(systemLogic.actors ?? {})) add(`actors/${encodeAddressSegment(key)}`, logic);
  add('@xstate.listener', listenerLogic);
  add('@xstate.subscription', subscriptionLogic);
  return result;
}
class SystemReduction {
  constructor(logic, snapshot, maxSteps = 10_000) {
    this.snapshot = void 0;
    this.effects = [];
    this.logic = void 0;
    this.handles = new Map();
    this.snapshots = new Map();
    this.initialEffects = new Map();
    this.stopping = new Set();
    this.deadlines = new IndexedHeap((a, b) => a.dueAt < b.dueAt || a.dueAt === b.dueAt && a.sequence < b.sequence);
    this.effectNames = new Map([[systemLogger, '@xstate.log']]);
    this.mapperNames = void 0;
    this.mappers = void 0;
    this.remaining = void 0;
    if (!Number.isSafeInteger(maxSteps) || maxSteps < 1) throw new Error('maxSteps must be a positive integer.');
    // TODO(v7): remove with legacySnapshot.ts.
    snapshot = upgradeLegacySystemSnapshot(snapshot);
    this.logic = definitions(logic);
    this.mappers = logic.mappers ?? {};
    this.mapperNames = new Map(Object.entries(this.mappers).map(([key, mapper]) => [mapper, key]));
    for (const [key, implementation] of Object.entries(logic.effects ?? {})) this.effectNames.set(implementation, key);
    for (const [key, definition] of this.logic) {
      for (const [name, implementation] of Object.entries(definition.sources?.actions ?? {})) {
        if (typeof implementation === 'function' && !this.effectNames.has(implementation)) this.effectNames.set(implementation, `${key}/actions/${encodeAddressSegment(name)}`);
      }
    }
    this.snapshot = {
      ...snapshot,
      actors: Object.assign(Object.create(null), snapshot.actors),
      registry: Object.assign(Object.create(null), snapshot.registry),
      messages: [...snapshot.messages],
      timers: Object.fromEntries(snapshot.timers.map(timer => [systemTimerKey(timer.source, timer.event), timer])),
      externalEffects: {
        ...snapshot.externalEffects
      },
      counters: {
        ...snapshot.counters
      }
    };
    this.remaining = maxSteps;
    for (const timer of snapshot.timers) this.deadlines.push(timer);
  }
  step() {
    if (--this.remaining < 0) throw new Error('System transition exceeded maxSteps; the input snapshot is unchanged.');
  }
  reference(actor) {
    return {
      '@actor': actor.address,
      incarnation: actor.sessionId
    };
  }
  current(ref) {
    const actor = this.snapshot.actors[ref['@actor']];
    return actor?.incarnation === ref.incarnation ? actor : undefined;
  }
  decode(value, machine) {
    if (isReference(value)) return this.handle(value);
    if (!value || typeof value !== 'object') return value;
    if (typeof value['@systemMapper'] === 'string') {
      const mapper = Object.hasOwn(this.mappers, value['@systemMapper']) && this.mappers[value['@systemMapper']];
      if (!mapper) throw new Error(`Missing pure mapper '${value['@systemMapper']}'.`);
      return mapper;
    }
    if (typeof value['@stateNode'] === 'string') return machine.getStateNodeById(value['@stateNode']);
    if (typeof value['@error'] === 'string') {
      const error = new Error(value.message);
      error.name = value['@error'];
      if (error.name === 'TimeoutError') Object.setPrototypeOf(error, TimeoutError.prototype);
      return error;
    }
    if (Array.isArray(value)) return value.map(item => this.decode(item, machine));
    return Object.fromEntries(Object.entries(value).map(([key, item]) => [key, this.decode(item, machine)]));
  }
  encode(value) {
    return encode(value, new Set(), this.mapperNames);
  }
  attachedKind(actor) {
    return this.logic.get(actor.src)?.[systemLogicMetadata]?.kind;
  }
  forwardAttachment(ref, event, immediate = false) {
    if (!immediate) {
      this.enqueue(ref, ref, {
        type: XSTATE_ATTACHED_FORWARD,
        event
      });
      return;
    }
    this.process({
      source: ref,
      target: ref,
      event: this.encode({
        type: XSTATE_ATTACHED_FORWARD,
        event
      }),
      sequence: this.snapshot.counters.sequence++
    });
  }
  relayAttachments(source, emitted, immediate = false) {
    for (const actor of Object.values(this.snapshot.actors)) {
      const kind = this.attachedKind(actor);
      if (!actor.started || actor.snapshot.status !== 'active' || kind !== '@xstate.listener' && kind !== '@xstate.subscription') continue;
      const target = actor.input.actor;
      if (!target || target['@actor'] !== source['@actor'] || target.incarnation !== source.incarnation || !actor.parent || this.current(actor.parent)?.snapshot.status !== 'active') continue;
      const input = this.decode(actor.input);
      let event;
      if (kind === '@xstate.listener') {
        if (emitted && matchesEventDescriptor(emitted.type, input.eventType)) event = input.mapper(this.decode(this.encode(emitted)));
      } else if (!emitted) {
        const snapshot = this.hydrate(source);
        const mapper = input.mappers[snapshot.status === 'active' ? 'snapshot' : snapshot.status === 'done' ? 'done' : snapshot.status === 'error' ? 'error' : ''];
        if (mapper) event = mapper(snapshot.status === 'done' ? snapshot.output : snapshot.status === 'error' ? snapshot.error : snapshot);
      }
      if (event) this.forwardAttachment({
        '@actor': actor.address,
        incarnation: actor.incarnation
      }, event, immediate);
    }
  }
  stopAttachments(parent) {
    for (const actor of Object.values(this.snapshot.actors)) {
      const kind = this.attachedKind(actor);
      if ((kind === '@xstate.listener' || kind === '@xstate.subscription') && actor.parent?.['@actor'] === parent['@actor'] && actor.parent.incarnation === parent.incarnation) this.stop({
        '@actor': actor.address,
        incarnation: actor.incarnation
      });
    }
  }
  hydrate(ref) {
    const key = JSON.stringify(ref);
    if (this.snapshots.has(key)) return this.snapshots.get(key);
    const actor = this.current(ref);
    if (!actor) return {
      status: 'stopped',
      output: undefined,
      error: undefined
    };
    const logic = this.logic.get(actor.src);
    if (!logic || logic.version !== actor.logicVersion) throw new Error(`Actor definition/version mismatch for '${actor.address}'.`);
    const data = this.decode(actor.snapshot, logic);
    const snapshot = typeof logic.getStateNodeById === 'function' && data.nodeIds ? createMachineSnapshot({
      ...data,
      _stateInputs: data.stateInputs,
      _nextTimerId: data.nextTimerId,
      _nextTimerOccurrence: (data.timers ?? []).reduce((next, timer) => Math.max(next, (timer.occurrence ?? -1) + 1), data.nextTimerOccurrence ?? 0),
      _nextActorIds: data.nextActorIds,
      _nodes: data.nodeIds.map(id => logic.getStateNodeById(id))
    }, logic) : data;
    this.snapshots.set(key, snapshot);
    return snapshot;
  }
  handle(ref) {
    const key = JSON.stringify(ref);
    const existing = this.handles.get(key);
    if (existing) return existing;
    const actor = this.current(ref);
    const getState = () => this.current(ref) ?? actor;
    const getLogic = () => this.logic.get(getState()?.src ?? '');
    const getParent = () => {
      const parent = getState()?.parent;
      return parent && this.handle(parent);
    };
    const getSnapshot = () => this.hydrate(ref);
    const unsupported = () => {
      throw new Error('Use enqueue operations and systemTransition; live actor capabilities are unavailable in a pure snapshot.');
    };
    const handle = {
      [systemActorHandle]: true,
      id: actor?.id ?? ref['@actor'].split('/').at(-1),
      address: ref['@actor'],
      sessionId: ref.incarnation,
      get options() {
        return {
          _inert: true,
          input: getState()?.input
        };
      },
      get logic() {
        return getLogic();
      },
      get src() {
        return getState()?.src;
      },
      get registryKey() {
        return getState()?.registryKey;
      },
      get _parent() {
        return getParent();
      },
      get _snapshot() {
        return getSnapshot();
      },
      getSnapshot,
      send: unsupported,
      start: unsupported,
      stop: unsupported,
      subscribe: unsupported,
      on: unsupported,
      system: undefined
    };
    this.handles.set(key, handle);
    handle.system = this.system();
    return handle;
  }
  system() {
    return {
      createActorRef: (logic, options) => this.allocate(logic, options),
      initializeActorRef: (actor, input) => this.initializeActorRef(this.reference(actor), input),
      discardActorRef: actor => this.discardActorRef(this.reference(actor)),
      _unregister: actor => {
        this.stopping.add(JSON.stringify(this.reference(actor)));
        for (const [key, ref] of Object.entries(this.snapshot.registry)) {
          if (ref['@actor'] === actor.address && ref.incarnation === actor.sessionId) delete this.snapshot.registry[key];
        }
      },
      _getByAddress: address => {
        const actor = this.snapshot.actors[address];
        return actor?.snapshot.status === 'active' ? this.handle({
          '@actor': address,
          incarnation: actor.incarnation
        }) : undefined;
      },
      get: key => this.snapshot.registry[key] && this.handle(this.snapshot.registry[key]),
      getAll: () => Object.fromEntries(Object.entries(this.snapshot.registry).map(([key, ref]) => [key, this.handle(ref)])),
      _hasInspectionObservers: () => false,
      _sendInspectionEvent: () => {},
      _clock: {
        now: () => this.snapshot.now,
        setTimeout: () => {
          throw new Error('Timers must be declared as logical effects.');
        },
        clearTimeout: () => {
          throw new Error('Timers must be canceled as logical effects.');
        }
      }
    };
  }
  scope(ref, source) {
    const self = this.handle(ref);
    self._lastSourceRef = source && this.handle(source);
    return {
      self,
      system: self.system,
      id: self.id,
      sessionId: self.sessionId,
      logger: systemLogger,
      defer: () => {},
      emit: () => {
        throw new Error('Emit events through enqueue operations.');
      },
      actionExecutor: () => {
        throw new Error('Execute external effects outside system transitions.');
      },
      stopChild: () => {
        throw new Error('Stop children through enqueue operations.');
      }
    };
  }
  allocate(logic, options = {}) {
    this.step();
    const definition = [...this.logic].find(([, value]) => value === logic);
    if (!definition) throw new Error('Register dynamically spawned logic in systemLogic.actors.');
    const parent = options.parent && this.reference(options.parent);
    const id = options.id ?? `${getActorIdPrefix(options.src ?? logic)}:${this.snapshot.counters.actor}`;
    const address = `${parent ? parent['@actor'] + '/' : ''}${encodeAddressSegment(id)}`;
    const occupied = this.snapshot.actors[address];
    if (occupied?.snapshot.status === 'active') {
      const previous = {
        '@actor': address,
        incarnation: occupied.incarnation
      };
      if (!this.stopping.has(JSON.stringify(previous))) throw new Error(`Actor address '${address}' is already occupied.`);
      this.stop(previous);
    }
    const incarnation = String(this.snapshot.counters.actor++);
    const ref = {
      '@actor': address,
      incarnation
    };
    const state = {
      id,
      address,
      incarnation,
      src: definition[0],
      ...(logic.version !== undefined && {
        logicVersion: logic.version
      }),
      parent,
      registryKey: options.registryKey,
      syncSnapshot: options.syncSnapshot,
      started: false,
      input: this.encode(options.input),
      snapshot: {
        status: 'active',
        output: undefined,
        error: undefined
      }
    };
    if (options.registryKey && this.snapshot.registry[options.registryKey]) {
      throw new Error(`Registry key '${options.registryKey}' is already occupied.`);
    }
    this.snapshot.actors[address] = state;
    if (options.registryKey) {
      this.snapshot.registry[options.registryKey] = ref;
    }
    try {
      if (!options._deferInitialization) {
        this.initializeActorRef(ref, options.input);
      }
      return this.handle(ref);
    } catch (error) {
      this.discardActorRef(ref);
      throw error;
    }
  }
  initializeActorRef(ref, input) {
    const state = {
      ...this.current(ref),
      input: this.encode(input)
    };
    this.snapshot.actors[ref['@actor']] = state;
    const logic = this.logic.get(state.src);
    const scope = this.scope(ref);
    const result = logic.initialTransition(this.decode(state.input), scope);
    const [snapshot, effects] = finalizeTransitionResult(scope, undefined, result);
    this.store(ref, snapshot);
    this.initialEffects.set(JSON.stringify(ref), effects);
  }
  discardActorRef(ref) {
    const actor = this.current(ref);
    if (!actor || actor.started) return;
    for (const child of Object.values(this.snapshot.actors)) {
      if (child.parent?.['@actor'] === ref['@actor'] && child.parent.incarnation === ref.incarnation) {
        this.discardActorRef({
          '@actor': child.address,
          incarnation: child.incarnation
        });
      }
    }
    for (const [key, registered] of Object.entries(this.snapshot.registry)) {
      if (registered['@actor'] === ref['@actor'] && registered.incarnation === ref.incarnation) {
        delete this.snapshot.registry[key];
      }
    }
    const key = JSON.stringify(ref);
    delete this.snapshot.actors[ref['@actor']];
    this.snapshots.delete(key);
    this.initialEffects.delete(key);
    this.handles.delete(key);
    this.stopping.delete(key);
  }
  store(ref, snapshot) {
    const actor = this.current(ref);
    if (!actor) return;
    this.snapshots.set(JSON.stringify(ref), snapshot);
    this.snapshot.actors[ref['@actor']] = {
      ...actor,
      snapshot: snapshotData(snapshot, this.mapperNames)
    };
  }
  external(ref, effect) {
    const value = effect;
    // Enqueue callback markers have already run as part of pure calculation.
    if (value.kind === 'action' && value.action === undefined) return;
    const type = value.kind === 'action' && value.type !== '@xstate.effect' && value.type !== '@xstate.cleanup' ? this.effectNames.get(value.action) : value.type;
    if (type === undefined) throw new Error('Register callable external actions in systemLogic.effects or the machine action sources.');
    const id = `${this.snapshot.executionId}:${this.snapshot.counters.effect++}`;
    const params = typeof value.params?.action === 'function' ? Object.fromEntries(Object.entries(value.params).filter(([key]) => key !== 'action' && key !== 'args')) : value.params;
    const result = {
      id,
      source: ref,
      type,
      kind: value.kind === 'emit' ? 'emit' : value.type === '@xstate.deadLetter' ? 'builtin' : 'action',
      ...(params !== undefined && {
        params: this.encode(params)
      }),
      args: this.encode(value.args ?? []),
      ...(value.event && {
        event: this.encode(value.event)
      }),
      ...(value.reason && {
        reason: value.reason
      })
    };
    this.effects.push(result);
    this.snapshot.externalEffects[id] = result;
    if (value.kind === 'emit') this.relayAttachments(ref, value.event);
  }
  enqueue(source, target, event, timerOccurrence) {
    this.snapshot.messages.push({
      source,
      target,
      event: this.encode(event),
      sequence: this.snapshot.counters.sequence++,
      ...(timerOccurrence !== undefined && {
        timerOccurrence
      })
    });
  }
  cancel(ref, key) {
    const cancelled = key && systemTimerKey(ref, {
      type: 'xstate.timer',
      ...key
    });
    for (const [timerKey, timer] of Object.entries(this.snapshot.timers)) {
      if (timer.source['@actor'] === ref['@actor'] && timer.source.incarnation === ref.incarnation && (cancelled === undefined || timerKey === cancelled)) delete this.snapshot.timers[timerKey];
    }
  }
  effectsFor(ref, effects) {
    for (const effect of effects) {
      const value = effect;
      if (value.kind !== 'builtin') {
        this.external(ref, effect);
        continue;
      }
      switch (value.type) {
        case '@xstate.spawn':
          break;
        // Allocation already updated the snapshot.
        case '@xstate.start':
          this.start(this.reference(value.actor));
          break;
        case XSTATE_STOP_EFFECT:
          this.stop(this.reference(value.actor));
          break;
        case '@xstate.cancel':
          this.cancel(ref, readTimerKey(value));
          break;
        case '@xstate.raise':
        case '@xstate.sendTo':
          {
            if (value.delay !== undefined) {
              if (!Number.isFinite(value.delay) || value.delay < 0) throw new Error('System timer delays must be finite and nonnegative.');
              const key = getTimerKey(value);
              const actor = this.current(ref);
              if (!actor || !isLogicalTimerPending(actor.snapshot, key)) break;
              this.schedule(ref, value.delay, {
                type: 'xstate.timer',
                ...key,
                occurrence: value.occurrence
              });
            } else if (isSerializedActorRef(value.target)) {
              // A ref that went through JSON targets the current incarnation
              // at its address; without one the event is a dead letter.
              const target = this.snapshot.actors[value.target['@actor']];
              if (target?.snapshot.status === 'active' && (value.target.incarnation === undefined || value.target.incarnation === target.incarnation)) this.enqueue(ref, {
                '@actor': target.address,
                incarnation: target.incarnation
              }, value.event);else this.external(ref, {
                kind: 'builtin',
                type: '@xstate.deadLetter',
                event: value.event,
                reason: 'missingTarget',
                args: []
              });
            } else if (value.target) this.enqueue(ref, this.reference(value.target), value.event);
            break;
          }
        case '@xstate.terminate':
          this.terminate(ref);
          break;
        default:
          this.external(ref, effect);
      }
    }
  }
  schedule(ref, delay, event) {
    const dueAt = this.snapshot.now + delay;
    if (!Number.isFinite(delay) || delay < 0 || !Number.isFinite(dueAt)) throw new Error('System timer deadlines must be finite and delays nonnegative.');
    const timer = {
      source: ref,
      occurrence: this.snapshot.counters.timer++,
      scheduledAt: this.snapshot.now,
      dueAt,
      sequence: this.snapshot.counters.sequence++,
      event: this.encode(event)
    };
    // Rescheduling a pending timer replaces it.
    const key = systemTimerKey(ref, event);
    delete this.snapshot.timers[key];
    this.snapshot.timers[key] = timer;
    this.deadlines.push(timer);
  }
  start(ref) {
    const actor = this.current(ref);
    if (!actor || actor.started || actor.snapshot.status === 'stopped') return;
    this.snapshot.actors[ref['@actor']] = {
      ...actor,
      started: true
    };
    this.effectsFor(ref, this.initialEffects.get(JSON.stringify(ref)) ?? []);
    this.initialEffects.delete(JSON.stringify(ref));
    if (this.attachedKind(actor) === '@xstate.subscription') {
      const input = this.decode(actor.input);
      const target = this.reference(input.actor);
      const observed = this.current(target);
      // Live subscriptions immediately report already-published errors;
      // active/done snapshots are observed when their actor publishes them.
      if (observed?.started && observed.snapshot.status === 'error' && input.mappers.error && actor.parent) {
        this.forwardAttachment(ref, input.mappers.error(this.hydrate(target).error));
      }
    }
    if (this.current(ref)?.snapshot.status === 'active') this.relayAttachments(ref);
    const metadata = this.logic.get(actor.src)[systemLogicMetadata];
    if (metadata?.timeout !== undefined && this.current(ref)?.snapshot.status === 'active') {
      const delay = parseDelayToMilliseconds(metadata.timeout);
      if (delay === undefined) throw new Error('Unable to resolve async actor timeout.');
      this.schedule(ref, delay, {
        type: 'xstate.async.reject',
        data: new TimeoutError(metadata.timeout)
      });
    }
  }
  stop(ref) {
    const actor = this.current(ref);
    if (!actor || actor.snapshot.status !== 'active') return;
    this.process({
      source: ref,
      target: ref,
      event: {
        type: XSTATE_STOP
      },
      sequence: this.snapshot.counters.sequence++
    });
    this.cancel(ref);
    this.handle(ref).system._unregister(this.handle(ref));
    this.snapshot.messages = this.snapshot.messages.filter(message => message.target['@actor'] !== ref['@actor'] || message.target.incarnation !== ref.incarnation);
    this.cancelExternal(ref);
    this.stopAttachments(ref);
  }
  cancelExternal(ref) {
    for (const [id, effect] of Object.entries(this.snapshot.externalEffects)) {
      if (effect.kind !== 'action' || effect.type === '@xstate.cancelEffect' || effect.type === '@xstate.cleanup' || effect.source['@actor'] !== ref['@actor'] || effect.source.incarnation !== ref.incarnation) continue;
      delete this.snapshot.externalEffects[id];
      const cancellation = {
        id: `${this.snapshot.executionId}:${this.snapshot.counters.effect++}`,
        source: ref,
        kind: 'action',
        type: '@xstate.cancelEffect',
        params: {
          effectId: id
        }
      };
      this.effects.push(cancellation);
      this.snapshot.externalEffects[cancellation.id] = cancellation;
    }
  }
  terminate(ref) {
    const actor = this.current(ref);
    if (!actor) return;
    // Publish terminal observations before cleanup and the native parent event.
    this.relayAttachments(ref, undefined, true);
    this.cancel(ref);
    this.cancelExternal(ref);
    this.stopAttachments(ref);
    if (actor.parent) {
      const event = actor.snapshot.status === 'done' ? createDoneActorEvent(actor.id, this.decode(actor.snapshot.output), actor.incarnation) : createErrorActorEvent(actor.id, this.decode(actor.snapshot.error), actor.incarnation);
      this.enqueue(ref, actor.parent, event);
    }
  }
  process(message) {
    this.step();
    const actor = this.current(message.target);
    if (!actor || actor.snapshot.status !== 'active') return;
    if (message.event.type === 'xstate.timer' && message.timerOccurrence === undefined) {
      throw new Error('Only the system scheduler may deliver a timer occurrence.');
    }
    const logic = this.logic.get(actor.src);
    if (!logic) throw new Error(`Missing actor definition '${actor.src}'.`);
    if (logic.isInternalEventType?.(message.event.type) && (!message.source || message.source['@actor'] !== actor.address || message.source.incarnation !== actor.incarnation)) {
      throw new Error(`Internal event '${message.event.type}' cannot be injected into a pure system.`);
    }
    if (!message.source && /^(xstate\.after(?:\.|$)|xstate\.timeout(?:\.|$))/.test(message.event.type)) throw new Error('Select a pending timer instead of injecting its internal event.');
    const scope = this.scope(message.target, message.source);
    const previous = this.hydrate(message.target);
    const [snapshot, effects] = finalizeTransitionResult(scope, previous, logic.transition(previous, this.decode(message.event), scope));
    this.store(message.target, snapshot);
    this.effectsFor(message.target, effects);
    if (snapshot.status === 'active') this.relayAttachments(message.target);
    if (actor.syncSnapshot && actor.parent && snapshot.status === 'active') {
      this.enqueue(message.target, actor.parent, {
        type: 'xstate.snapshot.actor',
        actorId: actor.id,
        sessionId: actor.incarnation,
        snapshot: snapshotData(snapshot, this.mapperNames)
      });
    }
  }
  result() {
    return {
      ...this.snapshot,
      timers: Object.values(this.snapshot.timers)
    };
  }
  settle() {
    while (this.snapshot.messages.length) {
      const message = this.snapshot.messages.shift();
      this.process(message);
    }
  }
  advance(time) {
    if (!Number.isFinite(time) || time < this.snapshot.now) throw new Error('System time must be finite and cannot move backwards.');
    this.settle();
    while (true) {
      const timer = this.deadlines.peek();
      if (timer && this.snapshot.timers[systemTimerKey(timer.source, timer.event)] !== timer) {
        this.deadlines.pop();
        continue;
      }
      if (!timer || timer.dueAt > time) break;
      this.step();
      this.deadlines.pop();
      delete this.snapshot.timers[systemTimerKey(timer.source, timer.event)];
      this.snapshot.now = Math.max(this.snapshot.now, timer.dueAt);
      const actor = this.current(timer.source);
      const key = timer.event.type === 'xstate.timer' ? readTimerKey(timer.event) : undefined;
      if (!actor || actor.snapshot.status !== 'active' || key && !isLogicalTimerPending(actor.snapshot, key)) continue;
      this.enqueue(timer.source, timer.source, timer.event, timer.occurrence);
      this.settle();
    }
    this.snapshot.now = time;
  }
  send(path, event) {
    if (event.type === 'xstate.timer') {
      const actor = this.snapshot.actors[path];
      if (!actor) throw new Error(`Unknown actor address '${path}'.`);
      const timer = Object.values(this.snapshot.timers).find(pending => pending.source['@actor'] === path && pending.source.incarnation === actor.incarnation && pending.occurrence === event.occurrence);
      if (!timer) throw new Error('Select a current timer occurrence.');
      this.advance(timer.dueAt);
      return;
    }
    this.advance(this.snapshot.now);
    const actor = this.snapshot.actors[path];
    if (!actor) throw new Error(`Unknown actor address '${path}'.`);
    const ref = {
      '@actor': path,
      incarnation: actor.incarnation
    };
    if (event.type === 'xstate.system.effect.result') {
      const effect = this.snapshot.externalEffects[event.effectId];
      if (!effect || effect.source['@actor'] !== path || event.event && (effect.source.incarnation !== actor.incarnation || actor.snapshot.status !== 'active' || effect.type === '@xstate.cancelEffect' || effect.type === '@xstate.cleanup')) throw new Error('External effect result does not match its owner or is stale.');
      delete this.snapshot.externalEffects[event.effectId];
      if (event.event) {
        this.enqueue(ref, ref, event.event);
        this.settle();
      }
      return;
    }
    if (event.type === XSTATE_STOP) {
      this.stop(ref);
      this.settle();
      return;
    }
    if (event.type.startsWith('xstate.async.') || event.type.startsWith('xstate.logic.effect.')) throw new Error('Deliver external work results with xstate.system.effect.result.');
    this.enqueue(undefined, ref, event);
    this.settle();
  }
  initialize(input, id, registryKey) {
    const root = this.allocate(this.logic.get('root'), {
      id,
      input,
      registryKey
    });
    this.snapshot.root = root.address;
    this.start(this.reference(root));
    this.settle();
  }
}

/** Initialize all actors and return external work without executing it. @experimental */
function initialSystemTransition(systemLogic, options = {}) {
  const now = options.time ?? 0;
  if (!Number.isFinite(now) || now < 0) throw new Error('Initial system time must be finite and nonnegative.');
  const reduction = new SystemReduction(systemLogic, {
    root: '',
    executionId: options.executionId ?? 'system',
    now,
    actors: {},
    registry: {},
    messages: [],
    timers: [],
    externalEffects: {},
    counters: {
      actor: 0,
      timer: 0,
      sequence: 0,
      effect: 0
    }
  }, options.maxSteps);
  reduction.initialize(options.input, options.id ?? systemLogic.root.id ?? 'root', options.registryKey);
  return [reduction.result(), reduction.effects];
}

/** Complete actor macrosteps and immediate communication in an immutable snapshot. @experimental */
function systemTransition(systemLogic, snapshot, actorPath, event) {
  const reduction = new SystemReduction(systemLogic, snapshot);
  reduction.send(actorPath, event);
  return [reduction.result(), reduction.effects];
}

/** Process every due timer chronologically across the entire system snapshot. @experimental */
function advanceSystemTime(systemLogic, snapshot, options) {
  const reduction = new SystemReduction(systemLogic, snapshot, options.maxSteps);
  reduction.advance(options.time);
  return [reduction.result(), reduction.effects];
}

/**
 * Returns a promise that resolves to the `output` of the actor when it is done.
 *
 * @example
 *
 * ```ts
 * const machine = createMachine({
 *   // ...
 *   output: {
 *     count: 42
 *   }
 * });
 *
 * const actor = createActor(machine);
 *
 * actor.start();
 *
 * const output = await toPromise(actor);
 *
 * console.log(output);
 * // logs { count: 42 }
 * ```
 * @public
 */
function toPromise(actor) {
  return new Promise((resolve, reject) => {
    actor.subscribe({
      complete: () => {
        resolve(actor.getSnapshot().output);
      },
      error: reject
    });
  });
}

const defaultWaitForOptions = {
  timeout: Infinity // much more than 10 seconds
};

/**
 * Subscribes to an actor ref and waits for its emitted value to satisfy a
 * predicate, and then resolves with that value. Will throw if the desired state
 * is not reached after an optional timeout. (defaults to Infinity).
 *
 * @example
 *
 * ```js
 * const state = await waitFor(someService, (state) => {
 *   return state.hasTag('loaded');
 * });
 *
 * state.hasTag('loaded'); // true
 * ```
 *
 * @param actorRef The actor ref to subscribe to
 * @param predicate Determines if a value matches the condition to wait for
 * @param options
 * @returns A promise that eventually resolves to the emitted value that matches
 *   the condition
 * @public
 */
function waitFor(actorRef, predicate, options) {
  const resolvedOptions = {
    ...defaultWaitForOptions,
    ...options
  };
  return new Promise((res, rej) => {
    const {
      signal
    } = resolvedOptions;
    if (signal?.aborted) {
      // oxlint-disable-next-line typescript/prefer-promise-reject-errors
      rej(signal.reason);
      return;
    }
    let done = false;
    if (resolvedOptions.timeout < 0) {
      console.error('`timeout` passed to `waitFor` is negative and it will reject its internal promise immediately.');
    }
    const handle = resolvedOptions.timeout === Infinity ? undefined : setTimeout(() => {
      dispose();
      rej(new Error(`Timeout of ${resolvedOptions.timeout} ms exceeded` ));
    }, resolvedOptions.timeout);
    const dispose = () => {
      clearTimeout(handle);
      done = true;
      sub?.unsubscribe();
      if (abortListener) {
        signal.removeEventListener('abort', abortListener);
      }
    };
    function rejectWithDisposal(err) {
      dispose();
      // oxlint-disable-next-line typescript/prefer-promise-reject-errors
      rej(err);
    }
    function checkEmitted(emitted) {
      try {
        if (predicate(emitted)) {
          dispose();
          res(emitted);
        }
      } catch (error) {
        rejectWithDisposal(error);
      }
    }

    /**
     * If the `signal` option is provided, this will be the listener for its
     * `abort` event
     */
    let abortListener;
    // oxlint-disable-next-line prefer-const
    let sub; // avoid TDZ when disposing synchronously

    // See if the current snapshot already matches the predicate
    checkEmitted(actorRef.getSnapshot());
    if (done) {
      return;
    }

    // only define the `abortListener` if the `signal` option is provided
    if (signal) {
      abortListener = () => {
        dispose();
        // XState does not "own" the signal, so we should reject with its reason (if any)
        // oxlint-disable-next-line typescript/prefer-promise-reject-errors
        rej(signal.reason);
      };
      signal.addEventListener('abort', abortListener);
    }
    sub = actorRef.subscribe({
      next: checkEmitted,
      error: rejectWithDisposal,
      complete: () => {
        dispose();
        rej(new Error(`Actor terminated without satisfying predicate` ));
      }
    });
    if (done) {
      sub.unsubscribe();
    }
  });
}

export { SimulatedClock, createMachineFromCompiledConfig as _createMachineFromCompiledConfig, hotSwapActorLogic as _hotSwapActorLogic, advanceSystemTime, assertEvent, createMachine, createStateConfig, createSystem, getMachineSerializationDiagnostics, initialSystemTransition, machineConfigToJSON, machineFromJSON, machineToJSON, machineVersions, mapState, setup, systemTransition, toPromise, waitFor };
