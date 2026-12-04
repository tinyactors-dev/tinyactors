import { a1 as resolveRegisteredActorSource, a2 as allocateChildId, a3 as assertChildIdFree, a4 as reserveChildId, a5 as hasUnescapedDot, a6 as STATE_DELIMITER, a7 as mapValues, t as toArray, a8 as createInvokeId, a9 as getDelayedTransitions, aa as getCandidates, ab as evaluateCandidate, ac as formatTransition, ad as NULL_EVENT, ae as toTransitionConfigArray, af as matchesActorSession, ag as describeMachine, g as getAllStateNodes, b as getStateNodes, c as resolveInvokedActorLogic, ah as isDevelopment, ai as xstateError, q as isSerializedActorRef, a as assertUnreservedSourceName, aj as formatRouteTransitions, ak as resolveStateValue, f as createMachineSnapshot, al as isInFinalState, am as createInertActorScope, an as setInertActorScopeSnapshot, T as createDeadLetterEffect, ao as beginSpawnAllocation, ap as attachSnapshotActorRef, S as assertValid, aq as macrostep, ar as isInertActorScope, as as setSnapshotActorRef, at as cloneMachineSnapshot, au as selectEventTransitions, av as isRejection, aw as XSTATE_TIMER, m as matchesEventDescriptor, ax as selectNonConflictingTransitions, ay as getTransitionResult, az as hasEffect, aA as createErrorPlatformEvent, aB as withActorSelf, aC as resolveActionsWithContext, aD as freezeContext, aE as takeSpawnAllocationCounters, aF as mergeActorIdCounters, R as createInitEvent, aG as createSpawnEffect, aH as initialMicrostep, aI as createStartEffect, aJ as isStateId, aK as getPersistedSnapshot, aL as detachedScopes, aM as toStatePath, j as createActor } from './createActor-5e70ff4b.development.esm.js';

/** @public */

function createSpawner(actorScope, actors, spawnedChildren) {
  return (src, options) => {
    const referencedSrc = resolveRegisteredActorSource(actors, src);
    // Generated ids come from the same transaction allocator as `enq.spawn`,
    // so context-factory allocations persist with the snapshot and never
    // collide with later spawns.
    const id = options?.id ?? allocateChildId(actorScope, referencedSrc ?? src).id;
    if (options?.id !== undefined) {
      assertChildIdFree(actorScope, options.id);
      reserveChildId(actorScope, options.id);
    }
    const actor = actorScope.system.createActorRef(src, {
      id,
      parent: actorScope.self,
      syncSnapshot: options?.syncSnapshot,
      input: options?.input,
      src: referencedSrc ?? src,
      registryKey: options?.registryKey
    });
    spawnedChildren[actor.id] = actor;
    return actor;
  };
}

const cache = new WeakMap();
function memo$1(object, key, fn) {
  let memoizedData = cache.get(object);
  if (!memoizedData) {
    memoizedData = {
      [key]: fn()
    };
    cache.set(object, memoizedData);
  } else if (!(key in memoizedData)) {
    memoizedData[key] = fn();
  }
  return memoizedData[key];
}

const EMPTY_OBJECT = {};
const CHOICE_CONFIG_KEYS = ['invoke', 'after', 'on', 'entry', 'exit', 'always', 'states', 'initial', 'onDone', 'timeout', 'onTimeout', 'history', 'target', 'output'];
/** @public */
class StateNode {
  constructor(/** The raw config used to create the machine. */
  config, options) {
    this.config = config;
    /**
     * The relative key of the state node, which represents its location in the
     * overall state value.
     */
    this.key = void 0;
    /** The unique ID of the state node. */
    this.id = void 0;
    /**
     * The type of this state node:
     *
     * - `'atomic'` - no child state nodes
     * - `'compound'` - nested child state nodes (XOR)
     * - `'parallel'` - orthogonal nested child state nodes (AND)
     * - `'history'` - history state node
     * - `'choice'` - pure routing decision state node
     * - `'final'` - final state node
     */
    this.type = void 0;
    /** The string path from the root machine node to this node. */
    this.path = void 0;
    /** The child state nodes. */
    this.states = void 0;
    /**
     * The type of history on this state node. Can be:
     *
     * - `'shallow'` - recalls only top-level historical state value
     * - `'deep'` - recalls historical state value at all levels
     */
    this.history = void 0;
    /** The action(s) to be executed upon entering the state node. */
    this.entry = void 0;
    /** The action(s) to be executed upon exiting the state node. */
    this.exit = void 0;
    /** The parent state node. */
    this.parent = void 0;
    /** The root machine node. */
    this.machine = void 0;
    /**
     * The meta data associated with this state node, which will be returned in
     * State instances.
     */
    this.meta = void 0;
    /**
     * The output data sent with the `xstate.done.state` event if this is a final
     * state node.
     */
    this.output = void 0;
    /**
     * The order this state node appears. Corresponds to the implicit document
     * order.
     */
    this.order = -1;
    this.description = void 0;
    this.schemas = void 0;
    this.tags = [];
    this.transitions = void 0;
    this.always = void 0;
    this.invoke = void 0;
    this.on = void 0;
    this.after = void 0;
    this.events = void 0;
    this.ownEvents = void 0;
    this._candidateCache = void 0;
    this.parent = options._parent;
    this.key = options._key;
    this.machine = options._machine;
    if (this.parent && hasUnescapedDot(this.key)) {
      throw new Error(// The suggestion is written as a JS string literal.
      `State key "${this.key}" contains ".". Nest the states or escape it as "${this.key.replaceAll(/(?<!\\)\./g, '\\\\.')}".` );
    }
    this.path = this.parent ? this.parent.path.concat(this.key) : [];
    const firstStateKey = this.config.states ? Object.keys(this.config.states)[0] : undefined;
    // The implicit id is the path from the root, prefixed by the machine id
    // when it has one: `shop.checkout`, or `checkout` without a machine id.
    this.id = this.config.id || (this.machine.id ? [this.machine.id, ...this.path] : this.path).join(STATE_DELIMITER);
    this.type = this.config.type || (firstStateKey !== undefined ? 'compound' : this.config.history ? 'history' : 'atomic');
    this.description = this.config.description;
    this.schemas = this.config.schemas;
    validateStateNodeConfig(this);
    {
      warnOnFinalStateBehavior(this);
    }
    const existing = this.machine.idMap.get(this.id);
    // Valid keys escape their dots, so two implicit ids cannot coincide; an
    // explicit id that equals another id would make `#id` ambiguous.
    if (existing) {
      throw new Error(`Duplicate state id '${this.id}': the states at '${existing.path.join(STATE_DELIMITER)}' and '${this.path.join(STATE_DELIMITER)}' both have it. State ids must be unique; rename the explicit \`id\`.` );
    }
    this.order = this.machine.idMap.size;
    this.machine.idMap.set(this.id, this);
    this.states = this.config.states ? mapValues(this.config.states, (stateConfig, key) => {
      const stateNode = new StateNode(stateConfig, {
        _parent: this,
        _key: key,
        _machine: this.machine
      });
      return stateNode;
    }) : EMPTY_OBJECT;
    if (this.type === 'compound' && !this.config.initial) {
      throw new Error(`No initial state specified for compound state node "#${this.id}". Try adding { initial: "${firstStateKey}" } to the state config.` );
    }

    // History config
    this.history = this.config.history === true ? 'shallow' : this.config.history || false;
    this.entry = this.config.entry;
    this.exit = this.config.exit;
    this.meta = this.config.meta;
    this.output = this.type === 'final' || !this.parent ? this.config.output : undefined;
    this.tags = toArray(config.tags).slice();
    this.invoke = toArray(this.config.invoke).map((invokeConfig, i) => {
      const {
        src,
        registryKey
      } = invokeConfig;
      const invokeId = createInvokeId(this.id, i);
      const resolvedId = invokeConfig.id ?? invokeId;
      return {
        ...invokeConfig,
        // Registered (string) sources persist by key; inline logic has no
        // source key and restores through this invoke definition's id.
        src: typeof src === 'string' ? src : undefined,
        logic: src,
        id: resolvedId,
        registryKey
      };
    });
  }

  /** @internal */
  _initialize() {
    this.after = getDelayedTransitions(this);
    this.transitions = formatTransitions(this);
    if (this.type === 'choice') {
      this.always = formatChoiceTransitions(this);
    } else if (this.config.always) {
      this.always = mapTransitionConfigs(this, 'always', this.config.always, transition => formatTransition(this, NULL_EVENT, transition));
    }
    for (const key of Object.keys(this.states)) {
      this.states[key]._initialize();
    }
    this._refreshEventMetadata();
  }

  /** @internal */
  _refreshEventMetadata() {
    const on = {};
    const ownEvents = [];
    for (const [descriptor, transitions] of this.transitions) {
      on[descriptor] = transitions.slice();
      if (transitions.some(transition => transition.target || transition.reenter || transition.to)) {
        ownEvents.push(descriptor);
      }
    }
    this.on = on;
    this.ownEvents = ownEvents;
    const events = new Set(ownEvents);
    for (const state of Object.values(this.states)) {
      for (const event of state.events) {
        events.add(event);
      }
    }
    this.events = Array.from(events);
  }
  get initial() {
    return memo$1(this, 'initial', () => formatInitialTransition(this, this.config.initial));
  }

  /** @internal */
  next(snapshot, event, actorScope, selectionResults) {
    // Final states are inert: as in SCXML, they take no transitions.
    if (this.type === 'final') {
      return undefined;
    }
    let candidates = this._candidateCache?.get(event.type);
    if (!candidates) {
      candidates = getCandidates(this, event);
      (this._candidateCache ??= new Map()).set(event.type, candidates);
    }
    for (const candidate of candidates) {
      const guardPassed = evaluateCandidate(candidate, event, snapshot, this, actorScope, selectionResults);
      if (guardPassed) {
        return [candidate];
      }
    }
    return undefined;
  }
}
function validateStateNodeConfig(stateNode) {
  const config = stateNode.config;
  if (stateNode.type === 'history' && !(typeof config.target === 'string' && config.target.trim().length > 0 || Array.isArray(config.target) && config.target.length > 0 && config.target.every(target => typeof target === 'string' && target.trim().length > 0))) {
    throw new Error(`History state "${stateNode.id}" must declare a non-empty \`target\`.` );
  }
  if (stateNode.type !== 'choice') {
    if (config.choice !== undefined) {
      throw new Error(`State "${stateNode.id}" has \`choice\`, but \`choice\` can only be used with \`type: 'choice'\`.`);
    }
    return;
  }
  if (typeof config.choice !== 'function') {
    throw new Error(`Choice state "${stateNode.id}" must declare a \`choice\` function.` );
  }
  {
    for (const key of CHOICE_CONFIG_KEYS) {
      if (config[key] !== undefined) {
        throw new Error(`Choice state "${stateNode.id}" cannot declare \`${key}\`.`);
      }
    }
  }
}
const FINAL_STATE_IGNORED_KEYS = ['invoke', 'on', 'after'];

/**
 * Final states are inert: their `invoke`, `on` and `after` never run. Warn
 * instead of silently ignoring them.
 */
function warnOnFinalStateBehavior(stateNode) {
  if (stateNode.type !== 'final') {
    return;
  }
  const config = stateNode.config;
  const declared = FINAL_STATE_IGNORED_KEYS.filter(key => config[key] !== undefined);
  if (declared.length) {
    console.warn(`State "${stateNode.id}" is final and declares ${declared.map(key => `"${key}"`).join(', ')}; final states cannot run actors or take transitions.`);
  }
}
function formatChoiceTransitions(stateNode) {
  const choice = stateNode.config.choice;
  const validateChoiceResult = result => {
    if (!result || result.target === undefined) {
      throw new Error(`Choice state "${stateNode.id}" must resolve to a target.` );
    }
    {
      for (const key of ['actions', 'to']) {
        if (result[key] !== undefined) {
          throw new Error(`Choice state "${stateNode.id}" cannot declare \`${key}\` on a choice.`);
        }
      }
    }
    return result;
  };
  return [formatTransition(stateNode, NULL_EVENT, {
    to: args => validateChoiceResult(choice(args))
  })];
}
function mapTransitionConfigs(stateNode, name, transitionsConfig, mapper) {
  const transitionConfigs = toTransitionConfigArray(transitionsConfig, name, stateNode.id);
  const transitions = new Array(transitionConfigs.length);
  for (let i = 0; i < transitionConfigs.length; i++) {
    transitions[i] = mapper(transitionConfigs[i]);
  }
  return transitions;
}
function formatTransitions(stateNode) {
  const transitions = new Map();
  const addTransitions = (descriptor, additions) => {
    transitions.set(descriptor, [...(transitions.get(descriptor) ?? []), ...additions]);
  };
  if (stateNode.config.on) {
    for (const descriptor of Object.keys(stateNode.config.on)) {
      if (descriptor === NULL_EVENT) {
        throw new Error('Null events ("") cannot be specified as a transition key. Use `always: { ... }` instead.' );
      }
      const transitionsConfig = stateNode.config.on[descriptor];
      transitions.set(descriptor, mapTransitionConfigs(stateNode, descriptor, transitionsConfig, transition => formatTransition(stateNode, descriptor, transition)));
    }
  }
  if (stateNode.config.onDone) {
    const descriptor = 'xstate.done.state';
    addTransitions(descriptor, mapTransitionConfigs(stateNode, 'onDone', stateNode.config.onDone, transition => formatTransition(stateNode, descriptor, {
      ...transition,
      matches: {
        ...transition.matches,
        stateId: stateNode.id
      }
    })));
  }
  if (stateNode.config.onError) {
    const descriptor = 'xstate.error.*';
    transitions.set(descriptor, mapTransitionConfigs(stateNode, 'onError', stateNode.config.onError, transition => formatTransition(stateNode, descriptor, transition)));
  }
  const createCancelInvokeTimeoutTransition = (descriptor, timeoutKey, actorId) => formatTransition(stateNode, descriptor, {
    matches: {
      actorId
    },
    _eventMatcher: (event, snapshot) => matchesActorSession(event, snapshot, actorId),
    to: (_args, enq) => {
      enq.cancel(timeoutKey);
      return {};
    }
  });
  const formatInvokeCompletionTransition = (descriptor, transitionConfig, timeoutKey) => {
    const {
      target,
      to,
      reenter,
      ...rest
    } = transitionConfig;
    return formatTransition(stateNode, descriptor, {
      ...rest,
      reenter,
      to: (args, enq) => {
        if (to) {
          let didEnqueue = false;
          const trackingEnqueue = new Proxy(enq, {
            apply(target, thisArg, argArray) {
              didEnqueue = true;
              return Reflect.apply(target, thisArg, argArray);
            },
            get(target, prop, receiver) {
              const value = Reflect.get(target, prop, receiver);
              if (typeof value !== 'function') {
                return value;
              }
              return (...argArray) => {
                didEnqueue = true;
                return value.apply(target, argArray);
              };
            }
          });
          const result = to(args, trackingEnqueue);
          if (result !== undefined || didEnqueue) {
            enq.cancel(timeoutKey);
          }
          return result;
        }
        enq.cancel(timeoutKey);
        return {
          target,
          reenter
        };
      }
    });
  };
  for (const invokeDef of stateNode.invoke) {
    const withInvokeMatch = transition => ({
      ...transition,
      matches: {
        ...transition.matches,
        actorId: invokeDef.id
      },
      _eventMatcher: (event, snapshot) => matchesActorSession(event, snapshot, invokeDef.id)
    });
    // Built-in timers have no id; the invoke timeout is keyed by its event.
    const invokeTimeoutKey = invokeDef.timeout !== undefined ? {
      event: {
        type: 'xstate.timeout.actor',
        actorId: invokeDef.id
      }
    } : undefined;
    if (invokeDef.onDone) {
      const descriptor = 'xstate.done.actor';
      const invokeDoneTransitions = mapTransitionConfigs(stateNode, 'invoke.onDone', invokeDef.onDone, rawTransition => {
        const transition = withInvokeMatch(rawTransition);
        return invokeTimeoutKey ? formatInvokeCompletionTransition(descriptor, transition, invokeTimeoutKey) : formatTransition(stateNode, descriptor, transition);
      });
      if (invokeTimeoutKey) {
        invokeDoneTransitions.push(createCancelInvokeTimeoutTransition(descriptor, invokeTimeoutKey, invokeDef.id));
      }
      addTransitions(descriptor, invokeDoneTransitions);
    } else if (invokeTimeoutKey) {
      const descriptor = 'xstate.done.actor';
      addTransitions(descriptor, [createCancelInvokeTimeoutTransition(descriptor, invokeTimeoutKey, invokeDef.id)]);
    }
    if (invokeDef.onError) {
      const descriptor = 'xstate.error.actor';
      addTransitions(descriptor, mapTransitionConfigs(stateNode, 'invoke.onError', invokeDef.onError, rawTransition => {
        const transition = withInvokeMatch(rawTransition);
        return invokeTimeoutKey ? formatInvokeCompletionTransition(descriptor, transition, invokeTimeoutKey) : formatTransition(stateNode, descriptor, transition);
      }));
    }
    if (invokeDef.onSnapshot) {
      const descriptor = 'xstate.snapshot.actor';
      addTransitions(descriptor, mapTransitionConfigs(stateNode, 'invoke.onSnapshot', invokeDef.onSnapshot, transition => formatTransition(stateNode, descriptor, withInvokeMatch(transition))));
    }
  }
  for (const delayedTransition of stateNode.after) {
    let existing = transitions.get(delayedTransition.eventType);
    if (!existing) {
      existing = [];
      transitions.set(delayedTransition.eventType, existing);
    }
    existing.push(delayedTransition);
  }
  return transitions;
}
function formatInitialTransition(stateNode, _target) {
  const targetString = typeof _target === 'object' && _target !== null ? _target.target : _target;
  const input = typeof _target === 'object' && _target !== null ? _target.input : undefined;
  const to = typeof _target === 'object' && _target !== null ? _target.to : undefined;
  const meta = typeof _target === 'object' && _target !== null ? _target.meta : undefined;
  const description = typeof _target === 'object' && _target !== null ? _target.description : undefined;
  const targetStrings = Array.isArray(targetString) ? targetString : targetString ? [targetString] : [];
  const resolvedTargets = targetStrings.map(target => target.startsWith('#') ? stateNode.machine.getStateNodeById(target.slice(1)) : stateNode.states[target]);
  if (resolvedTargets.some(target => !target)) {
    throw new Error(`Initial state node "${targetStrings.find((_, index) => !resolvedTargets[index])}" not found on parent state node #${stateNode.id}` );
  }
  const transition = {
    source: stateNode,
    target: resolvedTargets.length ? resolvedTargets : undefined,
    input,
    to,
    meta,
    description
  };
  return transition;
}

// Structural validation of persisted machine snapshots.

/**
 * The error a machine reports when a persisted snapshot cannot represent one
 * of its states: the snapshot has an invalid state value, malformed children
 * or timers, or a child source that the machine cannot restore.
 * `restoreActor(machine, snapshot)` reports it as an `'error'` snapshot
 * instead of starting.
 *
 * @public
 */
class InvalidSnapshotError extends Error {
  constructor(message) {
    super(message);
    this.name = 'InvalidSnapshotError';
  }
}
function isSnapshotRecord(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}
function isTimerSequence(value) {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;
}
function isActorLogic(value) {
  return isSnapshotRecord(value) && typeof value.transition === 'function' && typeof value.getInitialSnapshot === 'function';
}
function validatePersistedStateValue(machine, stateValue, node, path) {
  if (typeof stateValue === 'string') {
    if (!Object.hasOwn(node.states, stateValue)) {
      throw new InvalidSnapshotError(`Persisted snapshot references state '${path.concat(stateValue).join('.')}' which does not exist on ${describeMachine(machine.id)}.` );
    }
    return;
  }
  const invalidValue = code => new InvalidSnapshotError(`Persisted snapshot for ${describeMachine(machine.id)} has an invalid state value${path.length ? ` at '${path.join('.')}'` : ''}: ${code === 22 ? 'expected a state name or an object of state values' : `state '${path.length ? path.join('.') : node.key}' is not parallel, so only one child state can be active`}.` );
  if (!stateValue || typeof stateValue !== 'object' || Array.isArray(stateValue)) {
    throw invalidValue(22);
  }
  const keys = Object.keys(stateValue);
  if (keys.length > 1 && node.type !== 'parallel') {
    throw invalidValue(23);
  }
  for (const key of keys) {
    const childNode = node.states[key];
    if (!childNode) {
      throw new InvalidSnapshotError(`Persisted snapshot references state '${path.concat(key).join('.')}' which does not exist on ${describeMachine(machine.id)}.` );
    }
    validatePersistedStateValue(machine, stateValue[key], childNode, path.concat(key));
  }
}
function validatePersistedSnapshot(machine, snapshot) {
  if (!isSnapshotRecord(snapshot)) {
    throw new InvalidSnapshotError(`Persisted snapshot for ${describeMachine(machine.id)} must be an object.` );
  }
  if (snapshot.value === undefined) {
    throw new InvalidSnapshotError(`Persisted snapshot for ${describeMachine(machine.id)} has no state value.` );
  }
  validatePersistedStateValue(machine, snapshot.value, machine.root, []);
  const nodes = Array.from(getAllStateNodes(getStateNodes(machine.root, snapshot.value)));
  if (!isSnapshotRecord(snapshot.children)) {
    throw new InvalidSnapshotError("Persisted snapshot has invalid 'children'." );
  }
  const childLogics = new Map();
  for (const [id, child] of Object.entries(snapshot.children)) {
    if (!isSnapshotRecord(child) || child.remote !== undefined && typeof child.remote !== 'boolean' || child.address !== undefined && typeof child.address !== 'string' || child.syncSnapshot !== undefined && typeof child.syncSnapshot !== 'boolean' || child.registryKey !== undefined && typeof child.registryKey !== 'string' || child.incarnation !== undefined && typeof child.incarnation !== 'string' || child.snapshot !== undefined && !isSnapshotRecord(child.snapshot)) {
      throw new InvalidSnapshotError(`Persisted snapshot has invalid child '${id}'.` );
    }
    if (child.remote === true) {
      if (typeof child.address !== 'string' || typeof child.src !== 'string') {
        throw new InvalidSnapshotError(`Unable to restore remote child '${id}': a child referenced by address requires a registered source key and an address.` );
      }
      continue;
    }
    if (child.src !== undefined && typeof child.src !== 'string' && !isActorLogic(child.src)) {
      throw new InvalidSnapshotError(`Persisted snapshot has invalid child '${id}'.` );
    }
    try {
      const logic = child.src === undefined ? resolveInvokedActorLogic(machine, nodes, id) : typeof child.src === 'string' ? Object.hasOwn(machine.sources.actors, child.src) ? machine.sources.actors[child.src] : undefined : child.src;
      if (!logic) {
        throw new InvalidSnapshotError(isDevelopment ? `Unable to restore child actor '${id}': child source '${typeof child.src === 'string' ? child.src : '<inline>'}' is not provided in ${describeMachine(machine.id)}.` : xstateError(29, id, typeof child.src === 'string' ? child.src : '<inline>'));
      }
      childLogics.set(id, logic);
    } catch (error) {
      if (error instanceof InvalidSnapshotError) {
        throw error;
      }
      throw new InvalidSnapshotError(error instanceof Error ? error.message : `Unable to restore child actor '${id}'.` );
    }
  }
  if (snapshot.timers !== undefined && !Array.isArray(snapshot.timers)) {
    throw new InvalidSnapshotError("Persisted snapshot has invalid 'timers'." );
  }
  for (const key of ['nextTimerId', 'nextTimerOccurrence']) {
    if (snapshot[key] !== undefined && !isTimerSequence(snapshot[key])) {
      throw new InvalidSnapshotError(`Persisted snapshot has an invalid timer counter '${key}'.` );
    }
  }
  for (const timer of snapshot.timers ?? []) {
    if (!isSnapshotRecord(timer) || typeof timer.delay !== 'number' || timer.type !== '@xstate.raise' && timer.type !== '@xstate.sendTo' || !isSnapshotRecord(timer.event) || typeof timer.event.type !== 'string' || timer.id !== undefined && typeof timer.id !== 'string' || timer.seq !== undefined && !isTimerSequence(timer.seq) || timer.occurrence !== undefined && !isTimerSequence(timer.occurrence) || timer.scheduledAt !== undefined && typeof timer.scheduledAt !== 'number' || !(typeof timer.target === 'string' || isSnapshotRecord(timer.target) && timer.target.type === 'parent' || isSerializedActorRef(timer.target))) {
      throw new InvalidSnapshotError('Persisted snapshot has invalid timer.' );
    }
    if (typeof timer.target === 'string' && timer.target !== 'self' && !Object.hasOwn(snapshot.children, timer.target)) {
      throw new InvalidSnapshotError(`Unable to restore timer: target actor '${timer.target}' is unavailable.` );
    }
  }
  return {
    nodes,
    childLogics
  };
}

const STATE_IDENTIFIER = '#';
let emptyCanActor;
let emptyCanActorScope;
function getEmptyCanActor() {
  // A minimal inert actor used purely as the `self`/`parent` argument when
  // dry-running transitions for `snapshot.can(...)`. Intentionally not built
  // on `createStepLogic` so `can()` does not pull that machinery into bundles.
  return emptyCanActor ??= createActor({
    transition: snapshot => [snapshot, []],
    initialTransition: () => [{
      status: 'active',
      output: undefined,
      error: undefined
    }, []],
    getInitialSnapshot: () => ({
      status: 'active',
      output: undefined,
      error: undefined
    }),
    getPersistedSnapshot: snapshot => snapshot
  });
}
function getEmptyCanActorScope() {
  if (emptyCanActorScope) {
    return emptyCanActorScope;
  }
  const actor = getEmptyCanActor();
  emptyCanActorScope = {
    self: actor,
    logger: () => {},
    id: '',
    sessionId: '',
    defer: () => {},
    system: actor.system,
    stopChild: () => {},
    emit: () => {},
    actionExecutor: () => {}
  };
  detachedScopes.add(emptyCanActorScope);
  return emptyCanActorScope;
}

/**
 * The development message for an id that matches no state. When a prefix of
 * the id is a state id and the rest resolves beneath it as a relative path,
 * suggests the target's own id.
 */
function describeUnknownStateId(idMap, id) {
  const message = `No state has id "${id}".`;
  const segments = toStatePath(id);
  for (let i = segments.length - 1; i > 0; i--) {
    let node = idMap.get(segments.slice(0, i).join(STATE_DELIMITER));
    for (let j = i; node && j < segments.length; j++) {
      node = node.states?.[segments[j]];
    }
    if (node) {
      return node.config.id ? `${message} Use "#${node.id}".` : `${message} Use "#${node.id}", or give that state an id.`;
    }
  }
  return message;
}

/** @public */
class StateMachine {
  constructor(/** The raw config used to create the machine. */
  config, sources, validator) {
    this.config = config;
    this.validator = validator;
    /**
     * Type-only marker for the actor's internal event protocol. `actor.send` and
     * `actor.trigger` read it to drop internal events from the public protocol,
     * so it must survive `stripInternal` into the published declarations. Not
     * `declare` (the build's babel pipeline rejects declare class fields); the
     * one `undefined` property this emits per machine instance is inert.
     */
    this._internalEventType = void 0;
    /** Type-only marker for transition metadata. Never assigned at runtime. */
    this._transitionMetaType = void 0;
    /**
     * Type-only marker for the declared input type. `getInitialSnapshot` takes
     * input optionally, so inferring input from it always adds `undefined`;
     * `InputFrom` reads this carrier instead. Method-shaped so it stays
     * bivariant like `getInitialSnapshot`. Never assigned at runtime.
     */
    this._inputType = void 0;
    /**
     * Type-level carriers for the machine's source maps and state schema. Type
     * helpers in integration packages read these to walk a machine's declared
     * actions, actors and invoked sources. They are never assigned at runtime.
     */
    this._actionMap = void 0;
    this._actorMap = void 0;
    this._stateSchema = void 0;
    /** The machine's own version. */
    this.version = void 0;
    this.schemas = void 0;
    this.sources = void 0;
    /** Runtime options for machine execution. */
    this.options = void 0;
    /** @internal */
    this.idMap = new Map();
    this.root = void 0;
    /**
     * Returns the machine itself, never a Proxy wrapped around it (a function
     * member is not wrapped by reactive proxies, so it still closes over the raw
     * instance). Persistence resolves state nodes through it, matching the
     * bound `transition` / `getInitialSnapshot`.
     *
     * @internal
     */
    this._raw = () => this;
    /**
     * The machine's `id`, or the empty string when the config declares none.
     * The root state node has this id; a machine without one has no `#id` root.
     */
    this.id = void 0;
    this.states = void 0;
    this.events = void 0;
    this.internalEventDescriptors = void 0;
    /** @internal Skips eventless-selection scans for machines without `always`. */
    this._hasEventlessTransitions = void 0;
    /**
     * Adapter hooks for actor-local transition evaluation state. Used by
     * `@xstate/scxml`; not part of the stable API.
     *
     * @experimental
     */
    this._microstepHooks = void 0;
    /**
     * The original JSON definition this machine was created from (set by
     * `machineFromJSON`), if any. Used by `machineToJSON` for lossless
     * round-trips.
     *
     * @internal
     */
    this._json = void 0;
    if (config.version !== undefined && !config.id) {
      // Persisted snapshots record `{ id, version }`; a version needs an id.
      throw new Error(`Machine with version '${config.version}' must declare an id.` );
    }
    this.id = config.id ?? '';
    this.sources = {
      actors: config.actors ?? {},
      actions: config.actions ?? {},
      delays: config.delays ?? {},
      guards: config.guards ?? {},
      ...sources
    };
    {
      for (const kind of ['actions', 'guards', 'actors', 'delays']) {
        for (const key of Object.keys(this.sources[kind])) {
          assertUnreservedSourceName(kind, key);
        }
      }
    }
    this.version = this.config.version;
    this.schemas = this.config.schemas;
    this.internalEventDescriptors = Object.keys(this.schemas?.internalEvents ?? {});
    this.options = {
      ...this.config.options
    };
    this.transition = this.transition.bind(this);
    this.initialTransition = this.initialTransition.bind(this);
    this.getInitialSnapshot = this.getInitialSnapshot.bind(this);
    this.getPersistedSnapshot = this.getPersistedSnapshot.bind(this);
    this.start = this.start.bind(this);
    this.root = new StateNode(config, {
      _key: this.id,
      _machine: this
    });
    this.root._initialize();
    formatRouteTransitions(this.root);
    this.root._refreshEventMetadata();
    this._hasEventlessTransitions = Array.from(this.idMap.values()).some(stateNode => !!stateNode.always?.length);
    this.states = this.root.states; // TODO: remove!
    this.events = this.root.events;
  }

  /**
   * Clones this state machine with the provided sources.
   *
   * @param sources Options (`actions`, `guards`, `actors`, `delays`) to
   *   recursively merge with the existing options.
   * @returns A new `StateMachine` instance with the provided sources.
   */
  provide(sources) {
    const {
      actions,
      guards,
      actors,
      delays
    } = this.sources;
    const provided = new StateMachine(this.config, {
      actions: {
        ...actions,
        ...sources.actions
      },
      guards: {
        ...guards,
        ...sources.guards
      },
      actors: {
        ...actors,
        ...sources.actors
      },
      delays: {
        ...delays,
        ...sources.delays
      }
    }, this.validator);
    // Providing sources does not change the serializable definition.
    provided._json = this._json;
    provided.internalEventDescriptors = this.internalEventDescriptors;
    provided._microstepHooks = this._microstepHooks;
    return provided;
  }
  resolveState(config) {
    const resolvedStateValue = resolveStateValue(this.root, config.value);
    const nodeSet = getAllStateNodes(getStateNodes(this.root, resolvedStateValue));
    const nodes = [...nodeSet];
    return createMachineSnapshot({
      _nodes: nodes,
      value: resolvedStateValue,
      context: config.context || {},
      children: {},
      status: isInFinalState(nodeSet, this.root) ? 'done' : config.status || 'active',
      output: config.output,
      error: config.error,
      historyValue: config.historyValue
    }, this);
  }

  /**
   * Determines the next snapshot given the current `snapshot` and received
   * `event`. Calculates a full macrostep from all microsteps.
   *
   * @param snapshot The current snapshot
   * @param event The received event
   */
  transition(snapshot, event, actorScope) {
    const usesInertScope = !actorScope;
    const resolvedActorScope = actorScope ?? createInertActorScope(this, snapshot);
    if (usesInertScope) {
      setInertActorScopeSnapshot(resolvedActorScope, snapshot, false);
    }
    if (this.validator) {
      const sourceRef = actorScope && actorScope.self._lastSourceRef;
      const eventOrigin = sourceRef ? 'actor' : 'external';
      const error = this.validator.check({
        kind: 'event',
        logic: this,
        event,
        eventOrigin
      });
      if (error) {
        // Boundary fault: an invalid event arriving from outside the machine
        // is rejected (never delivered), not routed to the error channel. The
        // snapshot is returned unchanged; the rejection is represented as an
        // effect so hosts and the actor runtime can report it.
        return [snapshot, [createDeadLetterEffect(resolvedActorScope, sourceRef, event, 'invalidEvent', {
          issues: error.issues,
          error
        })]];
      }
    }
    beginSpawnAllocation(resolvedActorScope);
    const fastSnapshot = this._transitionFast(snapshot, event, resolvedActorScope);
    if (fastSnapshot) {
      if (usesInertScope) {
        setInertActorScopeSnapshot(resolvedActorScope, fastSnapshot, false);
      }
      const returnedSnapshot = usesInertScope && fastSnapshot !== snapshot ? attachSnapshotActorRef(resolvedActorScope, fastSnapshot) : this._attachPureActorRef(fastSnapshot, resolvedActorScope);
      if (this.validator) {
        assertValid(this.validator, {
          kind: 'result',
          logic: this,
          snapshot: returnedSnapshot,
          effects: []
        });
      }
      return [returnedSnapshot, []];
    }
    const {
      snapshot: nextSnapshot,
      microsteps
    } = macrostep(snapshot, event, resolvedActorScope, []);
    if (usesInertScope) {
      setInertActorScopeSnapshot(resolvedActorScope, nextSnapshot, false);
    }
    const returnedSnapshot = usesInertScope ? nextSnapshot === snapshot ? nextSnapshot : attachSnapshotActorRef(resolvedActorScope, nextSnapshot) : this._attachPureActorRef(nextSnapshot, resolvedActorScope);
    const effects = this._collectEffects(microsteps);
    if (this.validator) {
      assertValid(this.validator, {
        kind: 'result',
        logic: this,
        snapshot: returnedSnapshot,
        effects
      });
    }
    return [returnedSnapshot, effects];
  }
  _collectEffects(microsteps) {
    return microsteps.flatMap(([, actions]) => actions);
  }
  _attachPureActorRef(snapshot, actorScope, skipInitializingActor = false) {
    if (isInertActorScope(actorScope)) {
      return snapshot;
    }
    if (skipInitializingActor && actorScope.self._actorScope === actorScope && actorScope.self._snapshot === undefined) {
      return snapshot;
    }
    setSnapshotActorRef(snapshot, actorScope.self, actorScope.system);
    return snapshot;
  }
  _transitionFast(snapshot, event, actorScope) {
    if (snapshot.status !== 'active' || typeof snapshot.value !== 'string' || this.root.always?.length) {
      return undefined;
    }
    const sourceNode = this.root.states[snapshot.value];
    if (!sourceNode || sourceNode.type !== 'atomic' || sourceNode.exit || sourceNode.invoke.length || sourceNode.always?.length || sourceNode.after?.length) {
      return undefined;
    }
    const transitions = sourceNode.transitions.get(event.type);
    if (transitions?.length !== 1) {
      return undefined;
    }
    const selected = transitions[0];
    if (selected.guard || selected.actions || selected.to || selected.reenter || selected.input || typeof selected.context === 'function' || selected.target && selected.target.length !== 1) {
      return undefined;
    }
    const targetNode = selected.target?.[0] ?? sourceNode;
    const stateChanged = targetNode !== sourceNode;
    if (targetNode.parent !== this.root || targetNode.type !== 'atomic' || stateChanged && (targetNode.entry || targetNode.invoke.length || targetNode.always?.length || targetNode.after?.length)) {
      return undefined;
    }
    const context = selected.context !== undefined ? {
      ...snapshot.context,
      ...selected.context
    } : snapshot.context;
    if (!isInertActorScope(actorScope) && (actorScope.system._hasInspectionObservers?.() ?? true)) {
      const collectedMicrosteps = actorScope.self._collectedMicrosteps || [];
      collectedMicrosteps.push(selected);
      actorScope.self._collectedMicrosteps = collectedMicrosteps;
    }
    const rootInput = snapshot._stateInputs[this.root.id];
    return cloneMachineSnapshot(snapshot, {
      ...(context !== snapshot.context ? {
        context
      } : {}),
      ...(stateChanged ? {
        _nodes: [this.root, targetNode],
        // The source state exited, so only the root input remains.
        _stateInputs: rootInput ? {
          [this.root.id]: rootInput
        } : {}
      } : {})
    });
  }

  /**
   * Determines the next state given the current `state` and `event`. Calculates
   * a microstep.
   *
   * @param state The current state
   * @param event The received event
   */
  microstep(snapshot, event, actorScope) {
    const {
      microsteps
    } = macrostep(snapshot, event, actorScope, []);
    const snapshots = new Array(microsteps.length);
    for (let i = 0; i < microsteps.length; i++) {
      snapshots[i] = microsteps[i][0];
    }
    return snapshots;
  }
  getTransitionData(snapshot, event, actorScope, selectionResults = new Map(), includeRejections = false) {
    this._microstepHooks?.begin(actorScope.self);
    const transitions = selectEventTransitions(this.root, snapshot, event, actorScope, selectionResults);
    return includeRejections ? transitions : transitions.filter(t => !isRejection(selectionResults.get(t)?.result));
  }
  isInternalEventType(eventType) {
    if (eventType === XSTATE_TIMER) {
      return true;
    }
    for (const descriptor of this.internalEventDescriptors) {
      if (matchesEventDescriptor(eventType, descriptor)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Determines whether sending the `event` to the given snapshot would select a
   * non-forbidden transition. Backs `snapshot.can(...)`; lives here so that
   * non-machine bundles don't pay for the transition-resolution machinery.
   *
   * @internal
   */
  _canTransition(snapshot, event) {
    const {
      status
    } = this._checkTransition(snapshot, event);
    return status === 'accepted' || status === 'partial';
  }

  /** @internal */
  _checkTransition(snapshot, event) {
    if (snapshot.status !== 'active') return {
      status: 'unhandled'
    };
    const scope = getEmptyCanActorScope();
    const selections = new Map();
    const transitions = selectNonConflictingTransitions(this.getTransitionData(snapshot, event, scope, selections, true), snapshot, event, scope, selections);
    const rejections = [];
    let accepted = false;
    for (const transition of transitions) {
      const selection = selections.get(transition);
      if (isRejection(selection?.result)) {
        rejections.push({
          source: transition.source.id,
          reasons: selection.result.reject
        });
        continue;
      }
      if (transition.target !== undefined || selection?.reusable && selection.enabled) {
        accepted = true;
        continue;
      }
      const result = getTransitionResult(transition, snapshot, event, scope, {
        resolveActions: false,
        selectionResult: selection
      });
      if (result.targets?.length || result.context || !selection?.reusable && hasEffect(transition, snapshot.context, event, snapshot, scope)) accepted = true;
    }
    const [first, ...rest] = rejections;
    if (first) return {
      status: accepted ? 'partial' : 'rejected',
      rejections: [first, ...rest]
    };
    return {
      status: accepted ? 'accepted' : 'unhandled'
    };
  }

  /**
   * Returns the error event that the actor should transition with to recover
   * from an execution error, if any active state node declares `onError`.
   *
   * @internal
   */
  getExecutionErrorEvent(snapshot, error) {
    if (snapshot?.status !== 'active' || !snapshot.nodes?.some(stateNode => stateNode.config.onError)) {
      return undefined;
    }
    return createErrorPlatformEvent('execution', error);
  }

  /**
   * The initial state _before_ evaluating any microsteps. This "pre-initial"
   * state is provided to initial actions executed in the initial state.
   *
   * @internal
   */
  _getPreInitialState(actorScope, initEvent) {
    const {
      context
    } = this.config;
    const preInitial = createMachineSnapshot({
      context: typeof context !== 'function' && context ? context : {},
      _nodes: [this.root],
      children: {},
      status: 'active'
    }, this);
    if (typeof context === 'function') {
      const children = {};
      const spawn = createSpawner(actorScope, this.sources.actors, children);
      const resolvedContext = context(withActorSelf({
        spawn,
        input: initEvent.input,
        actors: this.sources.actors
      }, actorScope));
      const [nextState] = resolveActionsWithContext(preInitial, initEvent, actorScope, []);
      if (resolvedContext) {
        nextState.context = resolvedContext;
        {
          freezeContext(resolvedContext);
        }
      }
      if (Object.keys(children).length > 0) {
        nextState.children = {
          ...nextState.children,
          ...children
        };
        // Commit the transaction counters so context-factory allocations
        // persist with the snapshot: a freed id is never handed out again
        // after a restore or in a fresh replay process. (The spawner already
        // registered each child for string-id resolution.)
        const counters = takeSpawnAllocationCounters(actorScope);
        if (counters) {
          nextState._nextActorIds = mergeActorIdCounters(nextState._nextActorIds, counters);
        }
      }
      return nextState;
    }
    return preInitial;
  }

  /**
   * Returns the initial `State` instance, with reference to `self` as an
   * `ActorRef`.
   */
  getInitialSnapshot(actorScope, input) {
    return this.initialTransition(input, actorScope)[0];
  }
  initialTransition(input, actorScope) {
    if (this.validator) {
      assertValid(this.validator, {
        kind: 'input',
        logic: this,
        input
      });
    }
    const usesInertScope = !actorScope;
    const resolvedActorScope = actorScope ?? createInertActorScope(this);
    beginSpawnAllocation(resolvedActorScope);
    const initEvent = createInitEvent(input); // TODO: fix;
    const internalQueue = [];
    const finalizeInitialResult = (macroState, microsteps) => {
      if (usesInertScope) {
        setInertActorScopeSnapshot(resolvedActorScope, macroState, false);
      }
      const returnedSnapshot = usesInertScope ? attachSnapshotActorRef(resolvedActorScope, macroState) : this._attachPureActorRef(macroState, resolvedActorScope, true);
      const effects = this._collectEffects(microsteps);
      // Error snapshots may carry synthetic context (e.g. when the context
      // factory throws); validating them would mask the original error.
      if (this.validator && macroState.status !== 'error') {
        assertValid(this.validator, {
          kind: 'result',
          logic: this,
          snapshot: returnedSnapshot,
          effects
        });
      }
      return [returnedSnapshot, effects];
    };
    let preInitialState;
    try {
      preInitialState = this._getPreInitialState(resolvedActorScope, initEvent);
    } catch (error) {
      // Keep the machine snapshot shape (e.g. `matches`) on error snapshots
      // when initialization (e.g. the context factory) throws.
      const errorSnapshot = cloneMachineSnapshot(createMachineSnapshot({
        context: typeof this.config.context !== 'function' && this.config.context ? this.config.context : {},
        _nodes: [this.root],
        children: {},
        status: 'active'
      }, this), {
        status: 'error',
        error
      });
      return finalizeInitialResult(errorSnapshot, []);
    }
    const contextSpawnEffects = Object.values(preInitialState.children).filter(Boolean).map(actor => createSpawnEffect(actor));
    try {
      const [nextState, initialActions] = initialMicrostep(this.root, preInitialState, resolvedActorScope, initEvent, internalQueue);
      const {
        snapshot: macroState,
        microsteps
      } = macrostep(nextState, initEvent, resolvedActorScope, internalQueue, [[nextState, [...contextSpawnEffects, ...initialActions]]]);
      return finalizeInitialResult(macroState, microsteps);
    } catch (err) {
      if (!this.root.config.onError) {
        throw err;
      }
      const errorEvent = createErrorPlatformEvent('execution', err);
      const errorMacrostep = macrostep(preInitialState, errorEvent, resolvedActorScope, [], [[preInitialState, contextSpawnEffects]]);
      return finalizeInitialResult(errorMacrostep.snapshot, errorMacrostep.microsteps);
    }
  }
  start(snapshot, actorScope) {
    // Start rehydrated children that were active when persisted. Freshly
    // invoked/spawned children are NOT started here — they start via deferred
    // `@xstate.start` actions so sync start errors route to `onError`.
    if (!snapshot?.children) {
      return;
    }
    const children = snapshot.children;
    for (const childId in children) {
      if (!Object.hasOwn(children, childId)) {
        continue;
      }
      const child = children[childId];
      if (child._rehydrated && child.getSnapshot?.().status === 'active') {
        if (actorScope) {
          actorScope.actionExecutor(createStartEffect(child));
        } else {
          void child.system.startActor(child);
        }
      }
    }
  }
  getStateNodeById(stateId) {
    // `#id` is an exact id lookup: the text after `#` is never split into a
    // path. It names a state's explicit `id` or its implicit id.
    const hasPrefix = isStateId(stateId);
    const id = hasPrefix ? stateId.slice(STATE_IDENTIFIER.length) : stateId;
    if (id === '' && hasPrefix) {
      throw new Error(this.id ? `State id '#' is empty. Target the root of ${describeMachine(this.id)} with '#${this.id}'.` : "State id '#' is empty: the root of a machine without an `id` cannot be referenced by id. Give the machine an `id` to reference its root as '#<id>'.");
    }
    const stateNode = this.idMap.get(id);
    if (stateNode) {
      return stateNode;
    }
    throw new Error(describeUnknownStateId(this.idMap, id) );
  }
  getPersistedSnapshot(snapshot, options) {
    return getPersistedSnapshot(snapshot, options);
  }
}

/** @public */

function findEventSchema(schemas, eventType) {
  if (!schemas) {
    return undefined;
  }
  if (Object.hasOwn(schemas, eventType)) {
    return schemas[eventType];
  }
  const descriptor = Object.keys(schemas).find(key => matchesEventDescriptor(eventType, key));
  return descriptor === undefined ? undefined : schemas[descriptor];
}
function memo(cache, key, create) {
  let value = cache.get(key);
  if (!value) {
    cache.set(key, value = create());
  }
  return value;
}
const snapshotSchemas = new WeakMap();
const historicalEventSchemas = new WeakMap();
const eventSchemas = new WeakMap();

/**
 * Standard Schema for snapshots persisted by `machine` (its version): checks
 * the snapshot structure against the machine's states and children, and the
 * context against `schemas.context`.
 *
 * @public
 */
function snapshotSchema(machine) {
  return memo(snapshotSchemas, machine, () => ({
    '~standard': {
      version: 1,
      vendor: 'xstate',
      validate: async value => {
        if (value === null || typeof value !== 'object') {
          return {
            issues: [{
              message: 'Expected a persisted snapshot.'
            }]
          };
        }
        const snapshot = {
          historyValue: {},
          timers: [],
          ...value
        };
        const contextSchema = machine.schemas?.context;
        let context = snapshot.context;
        if (contextSchema) {
          const result = await contextSchema['~standard'].validate(context);
          if (result.issues) {
            return {
              issues: [{
                message: `Invalid context for machine '${machine.id}' version '${machine.version}': ${result.issues[0]?.message}`
              }]
            };
          }
          context = result.value;
        }
        for (const key of ['value', 'children']) {
          if (!(key in snapshot)) {
            return {
              issues: [{
                message: `Persisted snapshot is missing '${key}'.`
              }]
            };
          }
        }
        if (!['active', 'done', 'error', 'stopped'].includes(snapshot.status)) {
          return {
            issues: [{
              message: 'Persisted snapshot has invalid status.'
            }]
          };
        }
        if (!isSnapshotRecord(snapshot.historyValue)) {
          return {
            issues: [{
              message: "Persisted snapshot has invalid 'historyValue'."
            }]
          };
        }
        try {
          validatePersistedSnapshot(machine, snapshot);
        } catch (error) {
          return {
            issues: [{
              message: error instanceof Error ? error.message : 'Persisted snapshot has invalid state value.'
            }]
          };
        }
        return {
          value: {
            ...snapshot,
            context
          }
        };
      }
    }
  }));
}

/**
 * @internal Standard Schema for events in a machine's history, including
 * internal and runtime events that public input excludes.
 */
function historicalEventSchema(machine) {
  return memo(historicalEventSchemas, machine, () => ({
    '~standard': {
      version: 1,
      vendor: 'xstate',
      validate: async value => {
        if (value === null || typeof value !== 'object' || typeof value.type !== 'string') {
          return {
            issues: [{
              message: 'Expected an event object.'
            }]
          };
        }
        const event = value;
        const eventSchemas = machine.schemas?.events;
        const internalEventSchemas = machine.schemas?.internalEvents;
        const isFrameworkEvent = event.type.startsWith('xstate.') || event.type.startsWith('@xstate.');
        const schema = findEventSchema(internalEventSchemas, event.type) ?? findEventSchema(eventSchemas, event.type);
        if ((eventSchemas || internalEventSchemas) && !schema && !isFrameworkEvent) {
          return {
            issues: [{
              message: `Unknown event '${event.type}' for machine '${machine.id}' version '${machine.version}'.`
            }]
          };
        }
        if (!schema) {
          return {
            value: event
          };
        }
        const {
          type,
          ...payload
        } = event;
        const result = await schema['~standard'].validate(payload);
        if (result.issues) {
          return result;
        }
        if (result.value === null || typeof result.value !== 'object') {
          return {
            issues: [{
              message: 'Expected an event payload.'
            }]
          };
        }
        return {
          value: {
            ...result.value,
            type
          }
        };
      }
    }
  }));
}

/**
 * Standard Schema for complete public input events of `machine`; excludes
 * internal and runtime events.
 *
 * @public
 */
function eventSchema(machine) {
  return memo(eventSchemas, machine, () => ({
    '~standard': {
      version: 1,
      vendor: 'xstate',
      validate: async value => {
        const event = value;
        if (event && typeof event.type === 'string') {
          const internal = findEventSchema(machine.schemas?.internalEvents, event.type);
          const framework = event.type.startsWith('xstate.') || event.type.startsWith('@xstate.');
          if (internal || framework) {
            if (!internal && event.type === 'xstate.route') {
              const result = await historicalEventSchema(machine)['~standard'].validate(value);
              if (result.issues) {
                return result;
              }
              const to = result.value.to;
              const route = typeof to === 'string' && to.startsWith('#') ? machine.idMap.get(to.slice(1)) : undefined;
              if (route && route !== machine.root && route.config.id && route.config.route) {
                return {
                  value: result.value
                };
              }
            }
            return {
              issues: [{
                message: `Event '${event.type}' is not a public input event.`
              }]
            };
          }
        }
        return historicalEventSchema(machine)['~standard'].validate(value);
      }
    }
  }));
}

// TODO(v7): remove this module and its callers. It reads snapshots written by
// 6.0.0-beta.1, which used `$`- and `_`-prefixed field names that stores such
// as Convex reject. Snapshots are written with the new names only.

// Legacy marker key -> [new key, other keys the marker object may have].
const markers = {
  $actor: ['@actor', ['incarnation']],
  $error: ['@error', ['message']],
  $stateNode: ['@stateNode', []],
  $systemMapper: ['@systemMapper', []]
};
const fields = {
  _stateInputs: 'stateInputs',
  _nextTimerId: 'nextTimerId',
  _nextActorIds: 'nextActorIds'
};

// Persisted snapshots are JSON; live objects (actors, state nodes, errors)
// are left alone.
function isPlain(value) {
  if (!value || typeof value !== 'object') return false;
  const proto = Object.getPrototypeOf(value);
  return proto === Object.prototype || proto === null || Array.isArray(value);
}
function renameMarkers(value, allowed) {
  if (!isPlain(value)) return value;
  if (Array.isArray(value)) {
    const items = value.map(item => renameMarkers(item, allowed));
    return items.some((item, i) => item !== value[i]) ? items : value;
  }
  const keys = Object.keys(value);
  const legacy = keys.find(key => allowed.includes(key));
  if (legacy && typeof value[legacy] === 'string' && keys.every(key => key === legacy || markers[legacy][1].includes(key))) {
    const {
      [legacy]: name,
      ...rest
    } = value;
    return {
      [markers[legacy][0]]: name,
      ...rest
    };
  }
  let copy;
  for (const key of keys) {
    const item = renameMarkers(value[key], allowed);
    if (item !== value[key]) (copy ??= {
      ...value
    })[key] = item;
  }
  return copy ?? value;
}

// beta.1 always wrote `_nextTimerId` on machine snapshots. Current snapshots
// write `nextTimerId`, so marker-shaped data in them is left alone.
function isLegacyEnvelope(envelope) {
  return isPlain(envelope) && '_nextTimerId' in envelope && !('nextTimerId' in envelope);
}
function renameFields(envelope) {
  // A live machine snapshot keeps its `_`-prefixed in-memory fields.
  if (!isPlain(envelope) || typeof envelope.matches === 'function') return envelope;
  let copy;
  for (const [legacy, name] of Object.entries(fields)) {
    if (legacy in envelope && !(name in envelope)) {
      const {
        [legacy]: value,
        ...rest
      } = copy ?? envelope;
      copy = {
        ...rest,
        [name]: value
      };
    }
  }
  return copy ?? envelope;
}

/** Upgrades a persisted machine snapshot written by 6.0.0-beta.1. */
function upgradeLegacyPersistedSnapshot(snapshot) {
  if (snapshot?.machine && typeof snapshot.matches === 'function') return snapshot;
  if (!isLegacyEnvelope(snapshot)) return snapshot;
  return renameMarkers(renameFields(snapshot), ['$actor']);
}

/** Upgrades a `systemTransition` snapshot written by 6.0.0-beta.1. */
function upgradeLegacySystemSnapshot(snapshot) {
  const actors = Object.values(snapshot?.actors ?? {});
  if (!actors.some(actor => isLegacyEnvelope(actor?.snapshot))) return snapshot;
  const upgraded = renameMarkers(snapshot, Object.keys(markers));
  if (!upgraded?.actors) return upgraded;
  let renamed;
  for (const [address, actor] of Object.entries(upgraded.actors)) {
    const data = renameFields(actor?.snapshot);
    if (data !== actor?.snapshot) (renamed ??= {
      ...upgraded.actors
    })[address] = {
      ...actor,
      snapshot: data
    };
  }
  return renamed ? {
    ...upgraded,
    actors: renamed
  } : upgraded;
}

export { InvalidSnapshotError as I, StateMachine as S, StateNode as a, upgradeLegacyPersistedSnapshot as b, eventSchema as e, historicalEventSchema as h, snapshotSchema as s, upgradeLegacySystemSnapshot as u, validatePersistedSnapshot as v };
