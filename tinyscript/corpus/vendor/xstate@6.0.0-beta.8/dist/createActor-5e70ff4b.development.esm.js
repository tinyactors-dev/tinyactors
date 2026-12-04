var isDevelopment = true;

/**
 * Builds the production message for an XState error: the stable code, the
 * dynamic values, and a link to its entry in docs/errors.md. Development
 * builds use the full message instead, so call sites read `isDevelopment ?
 * fullMessage : xstateError(code, ...values)` and the full text tree-shakes
 * out of production bundles.
 */
function xstateError(code, ...values) {
  return `XState error E${code}${values.length ? ` (${values.map(value => typeof value === 'string' ? JSON.stringify(value) : String(value)).join(', ')})` : ''}. See https://github.com/statelyai/xstate/blob/next/docs/errors.md#e${code}`;
}

/**
 * Checks for leftover v5 configuration on hand-written machine configs, setup
 * configs and actor options. Keys that v6 would silently ignore throw in every
 * build; harmless leftovers only warn in development. Production builds throw
 * coded messages (see docs/errors.md), so the message tables below are
 * referenced from development branches only.
 */

const INLINE_TRANSITION = 'Use an inline transition function instead: return { target } when the condition passes, or undefined to reject the event (before any enq call, which would select the transition). Named guards are available as `guards.name(...)` in its arguments.';
const INLINE_ACTION = 'Use a single inline function `(args, enq) => { ... }`; call named actions with `enq(actions.name, params)`.';

// Keys that v6 would ignore or misread; each throws E1 in production.
const REMOVED_ROOT_KEY_NAMES = ['types', 'tsTypes', 'schema', 'internalEvents', 'services', 'devTools'];
const REMOVED_ROOT_KEYS = {
  types: '"types" was replaced by "schemas". Declare contracts under `schemas` (or `setup({ schemas })`), or use `types<T>()` inside `schemas` for type-only contracts.',
  tsTypes: '"tsTypes" (typegen) was removed. Declare contracts under `schemas` (or `setup({ schemas })`).',
  schema: '"schema" was replaced by "schemas". Declare contracts under `schemas` (or `setup({ schemas })`).',
  internalEvents: 'The top-level "internalEvents" list was removed. Declare private events under `schemas.internalEvents` instead, e.g. `schemas: { internalEvents: { tick: types<{}>() } }`.',
  services: '"services" was renamed. Provide actor logic under "actors" (or `setup({ actors })`).',
  devTools: '"devTools" was removed. Pass the "inspect" option to `createActor(...)` instead.'
};
const SETUP_INTERNAL_EVENTS = 'setup() has no "internalEvents" option. Declare private events under `schemas.internalEvents` instead, e.g. `setup({ schemas: { internalEvents: { tick: types<{}>() } } })`.';
const ACTIVITIES = 'uses "activities", which was removed. Invoke an actor with "invoke" instead.';

// Leftovers that change nothing in v6; reported in development only.
const HARMLESS_ROOT_KEYS = {
  predictableActionArguments: 'was removed with no replacement; v6 always runs effects in order.',
  preserveActionOrder: 'was removed with no replacement; v6 always runs effects in order.',
  strict: 'was removed with no replacement.'
};
const TRANSITION_KEYS = ['onDone', 'onError', 'onTimeout', 'always'];
const INVOKE_TRANSITION_KEYS = ['onDone', 'onError', 'onSnapshot', 'onTimeout'];
const SUFFIXED_LIFECYCLE = /^xstate\.(done\.actor|error\.actor|snapshot|done\.state|after)\.(.+)$/;
function checkLifecycleEventKey(eventType, stateId) {
  const match = SUFFIXED_LIFECYCLE.exec(eventType);
  // `xstate.done.actor.*` is a wildcard over the category type and still matches.
  // `xstate.snapshot.actor` is the v6 category type itself, and
  // `xstate.snapshot.actor.*` is a wildcard over it.
  if (!match || match[2] === '*' || match[1] === 'snapshot' && (match[2] === 'actor' || match[2] === 'actor.*')) return;
  const [, category, suffix] = match;
  const where = `Transition "${eventType}" in ${describeState(stateId)}`;
  const replacement = category === 'after' ? `Use \`after: { <delay>: ... }\` on the state, or key on 'xstate.after' and select \`matches: { stateId, delay }\`` : category === 'done.state' ? `Use "onDone" on the state, or key on 'xstate.done.state' with \`matches: { stateId: '${suffix}' }\`` : `Key on '${category === 'snapshot' ? 'xstate.snapshot.actor' : `xstate.${category}`}' with \`matches: { actorId: '${suffix}' }\`, or use the invoke's ${category === 'done.actor' ? '"onDone"' : category === 'error.actor' ? '"onError"' : '"onSnapshot"'}`;
  throw new Error(`${where} never fires: v6 lifecycle event types carry the id in a payload field instead of the type. ${replacement}.`);
}
function checkTransitions(transitions, name, stateId) {
  if (!transitions) return;
  for (const t of Array.isArray(transitions) ? transitions : [transitions]) {
    if (!t || typeof t !== 'object') continue;
    if (t.cond !== undefined) {
      throw new Error(`Transition "${name}" in ${describeState(stateId)} uses "cond", which was removed. ${INLINE_TRANSITION}` );
    }
    if (t.guard !== undefined) {
      throw new Error(`Transition "${name}" in ${describeState(stateId)} uses an object-form "guard", which was removed. ${INLINE_TRANSITION}` );
    }
    if (t.actions !== undefined) {
      throw new Error(`Transition "${name}" in ${describeState(stateId)} uses "actions", which was removed. Use an inline transition function \`(args, enq) => { ... }\` and queue effects on "enq"; call named actions with \`enq(actions.name, params)\`.` );
    }
  }
}

// The root of a machine without an id has the empty id.
function describeState(stateId) {
  return stateId ? `state "${stateId}"` : 'the root state';
}
function describeShape(value) {
  return Array.isArray(value) ? 'an array' : typeof value === 'string' ? `a string ("${value}")` : `a ${typeof value}`;
}
function capitalize(text) {
  return text.charAt(0).toUpperCase() + text.slice(1);
}
const UNGUARDED_INITIAL = 'Initial transitions cannot be guarded; use an "always" transition on the target state to redirect conditionally.';
function checkInitialTransition(initial, stateId) {
  if (!initial || typeof initial !== 'object') return;
  if (initial.cond !== undefined) {
    throw new Error(`Initial transition of ${describeState(stateId)} uses "cond", which was removed. ${UNGUARDED_INITIAL}` );
  }
  if (initial.guard !== undefined) {
    throw new Error(`Initial transition of ${describeState(stateId)} uses an object-form "guard", which was removed. ${UNGUARDED_INITIAL}` );
  }
  if (initial.actions !== undefined) {
    throw new Error(`Initial transition of ${describeState(stateId)} uses "actions", which was removed. Use a \`to: (args, enq) => { ... }\` function on the initial transition and queue effects on "enq", or an "entry" function on the target state.` );
  }
}
function checkStateNode(node, stateId) {
  checkInitialTransition(node.initial, stateId);
  if (node.activities !== undefined) {
    throw new Error(`${capitalize(describeState(stateId))} ${ACTIVITIES}` );
  }
  for (const key of ['entry', 'exit']) {
    const action = node[key];
    if (action !== undefined && typeof action !== 'function') {
      throw new Error(`${capitalize(describeState(stateId))} has ${describeShape(action)} as "${key}", which is not supported. ${INLINE_ACTION}` );
    }
  }
  if (node.on) {
    for (const eventType of Object.keys(node.on)) {
      checkLifecycleEventKey(eventType, stateId);
      checkTransitions(node.on[eventType], eventType, stateId);
    }
  }
  if (node.after) {
    for (const delay of Object.keys(node.after)) {
      checkTransitions(node.after[delay], `after.${delay}`, stateId);
    }
  }
  for (const key of TRANSITION_KEYS) {
    checkTransitions(node[key], key, stateId);
  }
  if (node.invoke) {
    for (const invoke of Array.isArray(node.invoke) ? node.invoke : [node.invoke]) {
      if (!invoke || typeof invoke !== 'object') continue;
      for (const key of INVOKE_TRANSITION_KEYS) {
        checkTransitions(invoke[key], `invoke.${key}`, stateId);
      }
    }
  }
  if (node.states) {
    for (const key of Object.keys(node.states)) {
      const child = node.states[key];
      if (child && typeof child === 'object') {
        checkStateNode(child, child.id ?? (stateId ? `${stateId}.${key}` : key));
      }
    }
  }
}

/**
 * Throws (or warns, for harmless leftovers) when a hand-written machine config
 * contains v5 keys that v6 would otherwise ignore or misread.
 */
function diagnoseAuthorConfig(config) {
  if (!config || typeof config !== 'object') return;
  for (const key of REMOVED_ROOT_KEY_NAMES) {
    if (config[key] !== undefined) {
      throw new Error(REMOVED_ROOT_KEYS[key] );
    }
  }
  {
    for (const key of Object.keys(HARMLESS_ROOT_KEYS)) {
      if (config[key] !== undefined) {
        console.warn(`Machine config "${key}" ${HARMLESS_ROOT_KEYS[key]}`);
      }
    }
  }
  checkStateNode(config, config.id ?? '');
}

/**
 * Throws when a `setup(...)` config contains a key that belongs elsewhere and
 * would otherwise be ignored.
 */
function diagnoseSetupConfig(config) {
  if (!config || typeof config !== 'object') return;
  if (config.internalEvents !== undefined) {
    throw new Error(SETUP_INTERNAL_EVENTS );
  }
}
const REMOVED_ACTOR_OPTIONS = {
  parent: 'The "parent" actor option was removed. Create child actors through invoke, spawn, or enq.spawn instead.',
  systemId: 'The "systemId" actor option was renamed. Use "registryKey": createActor(logic, { registryKey }), and look the actor up with system.get(registryKey).',
  state: 'The "state" actor option was removed. Restore persisted snapshots with restoreActor(logic, snapshot) from "xstate/persist".',
  snapshot: 'The "snapshot" actor option was removed. Restore persisted snapshots with restoreActor(logic, snapshot) from "xstate/persist".',
  devTools: 'The "devTools" actor option was removed. Pass the "inspect" option instead: createActor(logic, { inspect }).',
  deferEvents: 'The "deferEvents" actor option was removed. Events sent before start() are always queued until the actor starts.',
  execute: 'The "execute" actor option was removed. Effects always run when the actor processes an event; use transition() for pure, effect-free steps.'
};
const ACTOR_OPTIONS = new Set(['clock', 'logger', 'syncSnapshot', 'id', 'registryKey', 'input', 'simulate', 'src', 'inspect', 'onRejectedEvent', 'onUnhandledEvent', '_systemRef', '_sessionId', '_inert', '_restore']);

/**
 * Throws when `createActor(...)` options contain a key that v6 does not read,
 * so a misspelled or v5-era option fails instead of being ignored.
 */
function diagnoseActorOptions(options) {
  if (!options || typeof options !== 'object') return;
  for (const key of Object.keys(options)) {
    if (ACTOR_OPTIONS.has(key)) continue;
    throw new Error(REMOVED_ACTOR_OPTIONS[key] ?? `Unknown actor option "${key}". Supported options: ${[...ACTOR_OPTIONS].filter(name => !name.startsWith('_')).join(', ')}.` );
  }
}

const STATE_DELIMITER = '.';
const TARGETLESS_KEY = '';
const NULL_EVENT = '';
const STATE_IDENTIFIER = '#';
const WILDCARD = '*';
const XSTATE_INIT = 'xstate.init';
const XSTATE_START = '@xstate.start';
const XSTATE_SPAWN = '@xstate.spawn';
/** The event an actor receives when it is stopped. */
const XSTATE_STOP = 'xstate.stop';
/** The effect that stops a child actor. */
const XSTATE_STOP_EFFECT = '@xstate.stop';
const XSTATE_TERMINATE = '@xstate.terminate';
const XSTATE_TIMER = 'xstate.timer';
const XSTATE_LOGIC_EFFECT_RESOLVE = 'xstate.logic.effect.resolve';
const XSTATE_LOGIC_EFFECT_REJECT = 'xstate.logic.effect.reject';
const XSTATE_LOGIC_EFFECT_START = 'xstate.logic.effect.start';

const emptySubscription = {
  unsubscribe() {}
};
const restoreHint = 'or restore this snapshot with embedded children on the runtime that owns them.';

/** @internal */
function isRemoteActorRef(actorRef) {
  return actorRef._remote === true;
}

/**
 * @internal Whether a send target is an actor reference that went through
 * JSON (`actor.toJSON()`): plain data carrying an address, not an actor.
 */
function isSerializedActorRef(target) {
  if (typeof target !== 'object' || target === null || Array.isArray(target) || typeof target['@actor'] !== 'string') {
    return false;
  }
  for (const key in target) {
    if (key !== '@actor' && key !== 'incarnation') {
      return false;
    }
  }
  const incarnation = target.incarnation;
  return incarnation === undefined || typeof incarnation === 'string';
}

/** @internal The actor id that the last segment of an address encodes. */
function getAddressId(address) {
  const segment = address.slice(address.lastIndexOf('/') + 1);
  return segment.includes('%') ? segment.replaceAll('%2F', '/').replaceAll('%25', '%') : segment;
}

/** @internal The error reported when no live actor has a serialized address. */
function createMissingAddressError(target) {
  return new Error(target.incarnation === undefined ? `Unable to send event to actor '${target['@actor']}': no live actor has that address` : `Unable to send event to actor '${target['@actor']}' (incarnation '${target.incarnation}'): no live actor has that address and incarnation`);
}

/**
 * @internal The live actor a serialized ref names: the actor at its address,
 * and, when the ref carries an `incarnation`, only that incarnation. A ref
 * without one follows whichever actor is live at the address.
 */
function resolveSerializedActorRef(system, target) {
  const live = system._getByAddress?.(target['@actor']);
  return live && (target.incarnation === undefined || live.sessionId === target.incarnation) ? live : undefined;
}

/**
 * The lifecycle-only snapshot a remote handle exposes. `active` is accurate
 * by construction: a completion removes the child from its parent's
 * `children`, so a handle only exists while the child is presumed active,
 * and the terminal result arrives as a completion event instead of a
 * snapshot. Full snapshots are a co-location capability.
 */
const remoteSnapshot = Object.freeze({
  status: 'active',
  output: undefined,
  error: undefined
});

/**
 * Creates the inert ref `enq.spawn(...)` returns while a transition is only
 * evaluated (for example by `snapshot.can(...)`, or to resolve conflicting
 * transitions) and no actor is created. It carries the identity the spawn
 * would get, accepts and drops events, exposes the same lifecycle-only
 * snapshot as a remote handle, and serializes like any actor ref. Its address
 * is unknown when the evaluating scope is detached from the parent actor.
 *
 * @internal
 */
function createInertActorRef(options) {
  const {
    id,
    address
  } = options;
  const handle = {
    ref: undefined,
    id,
    address,
    src: options.src,
    sessionId: undefined,
    send() {},
    getSnapshot() {
      return remoteSnapshot;
    },
    subscribe() {
      return emptySubscription;
    },
    on() {
      return emptySubscription;
    },
    toJSON() {
      if (address === undefined) {
        throw new Error(`Cannot serialize actor ref '${id}': it was returned by a spawn during speculative transition evaluation, which creates no actor and has no parent address.` );
      }
      return {
        '@actor': address
      };
    }
  };
  const ref = handle;
  handle.ref = ref;
  return ref;
}

/**
 * Creates a location-transparent handle to an actor whose state lives with
 * another runtime. The handle is constructed from identity alone — no lookup
 * — and every send routes through the system's runtime; its state is not
 * synchronously readable.
 *
 * The surface is deliberately minimal: it covers every member the runtime
 * reaches for a restored child (send/_send, lifecycle via start/_stop and
 * system.stopActor, persistence, subscribe/on as inert subscriptions).
 * Members that only make sense for a co-located actor (public stop(),
 * select(), trigger) throw a descriptive error rather than being absent, so
 * calling one reports what went wrong instead of a bare TypeError. Observable
 * interop and _processingStatus are omitted entirely.
 *
 * @internal
 */
function createRemoteActorRef(system, options) {
  const handle = {
    _remote: true,
    // Self-reference so context persistence recognizes the handle as an
    // actor reference instead of recursing into it.
    ref: undefined,
    id: options.id,
    address: options.address,
    src: options.src,
    registryKey: options.registryKey,
    // The host-supplied incarnation token, when present: the owner's
    // sessionId for this child, letting this side drop stale completions and
    // journaled sends name the intended incarnation. Without one the handle
    // does not know the child's incarnation and the owning runtime is the
    // authority on staleness.
    sessionId: options.incarnation,
    system,
    _parent: options.parent,
    // Round-trips through persistence verbatim (undefined stays undefined,
    // so re-persisting is byte-stable); a remote handle cannot act on it
    // locally.
    _syncSnapshot: options.syncSnapshot,
    send(event) {
      void system.sendEvent(undefined, ref, event);
    },
    _send(event) {
      throw new Error(`Remote actor '${options.address}' has no local mailbox to receive "${event.type}". Its state lives with another runtime; install a runtime that can reach it (via \`createDurable\`'s adapter runtime operations, or \`system.runtime\`) before sending, ${restoreHint}` );
    },
    getSnapshot() {
      return remoteSnapshot;
    },
    getPersistedSnapshot() {
      throw new Error(`Cannot persist remote actor '${options.address}' from here: its state lives with the runtime that owns it. Persist it there, ${restoreHint}` );
    },
    start() {},
    _stop() {},
    stop() {
      throw new Error(`Cannot stop remote actor '${options.address}' directly: stopping is a co-located operation. Stop it through the system runtime that owns it (\`system.stopActor(ref)\`), ${restoreHint}` );
    },
    select() {
      throw new Error(`Cannot select from remote actor '${options.address}': its snapshot is not synchronously readable because its state lives with another runtime. Read it on the runtime that owns it, ${restoreHint}` );
    },
    get trigger() {
      throw new Error(`Remote actor '${options.address}' has no \`trigger\` shorthand: it requires a co-located actor. Use \`send(...)\`, which routes through the system runtime.` );
    },
    // Observation is a co-location capability: a remote handle never emits,
    // so subscriptions are inert rather than errors — generic observers may
    // attach to any ref.
    subscribe() {
      return emptySubscription;
    },
    on() {
      return emptySubscription;
    },
    _isRunning() {
      return false;
    },
    // The same shape Actor.toJSON produces, so serialized snapshots carry
    // one actor-reference shape whether a child is co-located or remote.
    toJSON() {
      return {
        '@actor': options.address
      };
    }
  };
  const ref = handle;
  handle.ref = ref;
  return ref;
}

const lifecycleDeliveries = new WeakMap();

/** @internal Marks an actor lifecycle notification for one delivery to its parent. */
function relayChildLifecycleEvent(source, target, event) {
  // Keep origin off the event payload. Hosts can inspect or serialize the
  // payload, but application sends cannot mint a local delivery.
  lifecycleDeliveries.set(Object.freeze(event), {
    source,
    target
  });
  return source.system._relay(source, target, event);
}

/** @internal */
function publishEmittedEvent(source, event, runtime) {
  source.system._notifyEmitted(source, event);
  return runtime.emitEvent(source, event);
}
function getStepEffect(actor, key) {
  const effects = actor.getSnapshot().effects;
  return effects && Object.prototype.hasOwnProperty.call(effects, key) ? effects[key] : undefined;
}

// Live promises belong to an actor incarnation, unlike its persisted journal.
// A restored active record has no promise here and must be retried locally.
const pendingSteps = new WeakMap();

/**
 * Runs one keyed step of an async actor with the built-in journal: the
 * result is memoized in the actor's own snapshot (`effects[key]`), so a
 * restored actor skips completed steps when its logic function re-runs.
 * Custom runtimes that implement `runStep` use this for the default local
 * behavior, the same way `deliverEvent` exposes local delivery.
 *
 * @experimental
 */
async function runStep(actor, key, exec, sendSelf = event => void actor.system.sendEvent(actor, actor, event)) {
  const effect = getStepEffect(actor, key);
  if (effect?.status === 'done') {
    return effect.output;
  }
  if (effect?.status === 'error') {
    throw effect.error;
  }
  const running = pendingSteps.get(actor)?.get(key);
  if (running) {
    return running;
  }
  if (actor.getSnapshot().status !== 'active') {
    throw new Error(`Actor terminated before step "${key}" completed` );
  }
  let resolve;
  let reject;
  const promise = new Promise((resolvePromise, rejectPromise) => {
    resolve = resolvePromise;
    reject = rejectPromise;
  });
  let steps = pendingSteps.get(actor);
  if (!steps) {
    steps = new Map();
    pendingSteps.set(actor, steps);
  }
  steps.set(key, promise);
  // oxlint-disable-next-line prefer-const
  let subscription;
  const cleanup = () => {
    subscription?.unsubscribe();
    steps.delete(key);
    if (!steps.size) {
      pendingSteps.delete(actor);
    }
  };
  void promise.then(cleanup, cleanup);
  subscription = actor.subscribe({
    error: reject,
    complete: () => reject(new Error(`Actor terminated before step "${key}" completed` ))
  });
  void (async () => {
    try {
      sendSelf({
        type: XSTATE_LOGIC_EFFECT_START,
        key
      });
      const output = await exec();
      if (actor.getSnapshot().status === 'active') {
        sendSelf({
          type: XSTATE_LOGIC_EFFECT_RESOLVE,
          key,
          output
        });
        resolve(output);
      }
    } catch (error) {
      if (actor.getSnapshot().status === 'active') {
        sendSelf({
          type: XSTATE_LOGIC_EFFECT_REJECT,
          key,
          error
        });
      }
      reject(error);
    }
  })().catch(reject);
  return promise;
}

/**
 * Delivers an event directly to a target actor, bypassing any installed host
 * runtime. Custom runtimes use this for the default local delivery behavior
 * inside their own `sendEvent` implementations.
 * Pass a co-located lifecycle notification through without cloning it.
 * For a remote lifecycle notification, supply the parent's current child
 * handle as `source` after the host verifies the notification's origin.
 *
 * @experimental
 */
function deliverEvent(source, target, event) {
  if (isSerializedActorRef(target)) {
    const serialized = target;
    const system = source?.system;
    const live = system && resolveSerializedActorRef(system, serialized);
    if (!live) {
      const error = createMissingAddressError(serialized);
      if (!system) {
        throw error;
      }
      void system.deadLetter(source, undefined, event, 'missingTarget', {
        targetId: getAddressId(serialized['@actor']),
        error
      });
      return;
    }
    target = live;
  }
  if (rejectUndeliverableEvent(source, target, event, true)) {
    return;
  }
  const runtimeTarget = target;
  runtimeTarget._send(event, source);
}

/**
 * Returns the boundary error preventing this delivery, if any: an internal
 * event type cannot cross an actor boundary from an external sender.
 */
function getEventBoundaryError(source, target, event, directDelivery) {
  switch (event.type) {
    case 'xstate.done.actor':
    case 'xstate.error.actor':
    case 'xstate.snapshot.actor':
      {
        const origin = lifecycleDeliveries.get(event);
        if (origin && origin.source === source && origin.target === target) {
          if (directDelivery) {
            lifecycleDeliveries.delete(event);
          }
          return undefined;
        }
        // Host adapters deliver decoded notifications directly from the
        // current remote child handle. Ordinary system sends have no such lane.
        if (directDelivery && source && isRemoteActorRef(source) && source._parent === target && source.id === event.actorId && typeof event.sessionId === 'string' && (source.sessionId === undefined || source.sessionId === event.sessionId) && target.getSnapshot().children?.[source.id] === source) {
          return undefined;
        }
        return lifecycleOriginError(event.type, target.id);
      }
    case 'xstate.done.state':
    case 'xstate.error.execution':
      return lifecycleOriginError(event.type, target.id);
  }
  const runtimeTarget = target;
  if (source !== target && runtimeTarget.logic?.isInternalEventType?.(event.type)) {
    return new Error(`Internal event "${event.type}" cannot be sent to actor "${target.id}" from outside.` );
  }
  return undefined;
}
function lifecycleOriginError(eventType, targetId) {
  return new Error(`Lifecycle event "${eventType}" was not delivered to actor "${targetId}" because it did not originate from the runtime.` );
}

/**
 * Reports unauthorized internal or lifecycle events as dead letters.
 * Returns `true` when the event must not be delivered.
 */
function rejectUndeliverableEvent(source, target, event, directDelivery = false) {
  const error = getEventBoundaryError(source, target, event, directDelivery);
  if (error) {
    void target.system.deadLetter(source, target, event, 'internalEvent', {
      error
    });
    return true;
  }
  return false;
}

/**
 * Publishes an actor's terminal result, notifying its parent and observers.
 * Custom runtimes use this for the default local behavior inside their own
 * `terminateActor` implementations.
 *
 * @experimental
 */
function terminateActor(actor, termination) {
  actor._terminate(termination);
}

/**
 * Stops an actor without producing a completion result. Custom runtimes use
 * this for the default local behavior inside their own `stopActor`
 * implementations.
 *
 * @experimental
 */
function stopActor(actor) {
  actor._stop();
}

class Mailbox {
  constructor(_process) {
    this._process = _process;
    this._active = false;
    this._current = null;
    this._last = null;
    this._deferred = void 0;
    this._processing = false;
    this._flushingDeferred = false;
  }
  start() {
    this._active = true;
    this.flush();
  }
  clear() {
    // we can't set _current to null because we might be currently processing
    // and enqueue following clear shouldn't start processing the enqueued item immediately
    if (this._current && this._processing) {
      this._current.next = null;
      this._last = this._current;
    } else {
      this._current = null;
      this._last = null;
    }
  }
  enqueue(event) {
    const enqueued = {
      value: event,
      next: null
    };
    if (this._current) {
      this._last.next = enqueued;
      this._last = enqueued;
      return;
    }
    this._current = enqueued;
    this._last = enqueued;
    if (this._active) {
      this.flush();
    }
  }
  defer(fn) {
    if (this._processing || this._flushingDeferred) {
      (this._deferred ??= []).push(fn);
    } else {
      fn();
    }
  }
  flush() {
    while (this._current) {
      // atm the given _process is responsible for implementing proper try/catch handling
      // we assume here that this won't throw in a way that can affect this mailbox
      const consumed = this._current;
      this._processing = true;
      try {
        this._process(consumed.value);
      } finally {
        this._processing = false;
      }
      this._current = consumed.next;
      if (!this._current) {
        this._last = null;
      }
      if (!this._flushingDeferred && this._deferred) {
        this._flushingDeferred = true;
        try {
          for (let i = 0; i < this._deferred.length; i++) {
            this._deferred[i]();
          }
        } finally {
          this._deferred = undefined;
          this._flushingDeferred = false;
        }
      }
    }
    this._last = null;
  }
}

// Runtime metadata stays outside pure snapshots. Timer objects survive unrelated
// transitions; a cancelled/replaced timer gets a new object and a new deadline.
const starts = new WeakMap();

/** @internal */
function getTimerStart(timer) {
  return starts.get(timer) ?? timer.scheduledAt;
}

/** @internal */
function recordTimerStart(timer, scheduledAt) {
  starts.set(timer, scheduledAt);
}

/**
 * @internal The identity fields of a built-in timer event (`after`, state and
 * invoke `timeout`), or `undefined` for any other event.
 */
function getBuiltInTimerIdentity(event) {
  const {
    stateId,
    delay,
    actorId
  } = event;
  switch (event.type) {
    case 'xstate.after':
      // Same field order as the event, so persisted events serialize alike.
      return {
        type: event.type,
        delay,
        stateId
      };
    case 'xstate.timeout.state':
      return {
        type: event.type,
        stateId
      };
    case 'xstate.timeout.actor':
      return {
        type: event.type,
        actorId
      };
  }
  return undefined;
}

/** @internal The key of a logical timer, effect or cancellation. */
function getTimerKey(timer) {
  if (timer.id !== undefined) {
    return {
      id: timer.id
    };
  }
  if (timer.seq !== undefined) {
    return {
      seq: timer.seq
    };
  }
  return {
    event: getBuiltInTimerIdentity(timer.event) ?? timer.event
  };
}

/**
 * @internal Reads the timer key carried by a firing input or cancellation
 * (`{ id }`, `{ seq }` or `{ event }` fields).
 */
function readTimerKey(input) {
  const value = input;
  if (typeof value.id === 'string') {
    return {
      id: value.id
    };
  }
  if (typeof value.seq === 'number') {
    return {
      seq: value.seq
    };
  }
  if (value.event && typeof value.event === 'object' && typeof value.event.type === 'string') {
    return {
      event: value.event
    };
  }
  return undefined;
}

/** @internal Whether a logical timer has the given key. */
function matchesTimerKey(timer, key) {
  if ('id' in key) {
    return timer.id === key.id;
  }
  if (timer.id !== undefined) {
    return false;
  }
  if ('seq' in key) {
    return timer.seq === key.seq;
  }
  if (timer.seq !== undefined) {
    return false;
  }
  const event = timer.event;
  const pattern = key.event;
  for (const field in pattern) {
    if (event[field] !== pattern[field]) {
      return false;
    }
  }
  return true;
}

/** @internal A private string form of a timer key, for in-memory maps. */
function serializeTimerKey(key) {
  if ('id' in key) {
    return JSON.stringify(['id', key.id]);
  }
  if ('seq' in key) {
    return JSON.stringify(['seq', key.seq]);
  }
  return JSON.stringify(['event', getBuiltInTimerIdentity(key.event) ?? key.event]);
}

/** @internal The private local-scheduler key of an actor's logical timer. */
function getScheduledTimerKey(actor, key) {
  return `${actor.sessionId}|${serializeTimerKey(key)}`;
}

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

function isReason(value) {
  return !!value && typeof value === 'object' && 'type' in value && typeof value.type === 'string';
}
function reject(reasons) {
  if (!Array.isArray(reasons)) {
    throw new Error('reject(...) requires a nonempty array of rejection objects with a string type.');
  }
  const parsed = [];
  for (const reason of reasons) {
    if (!isReason(reason)) throw new Error('reject(...) requires a nonempty array of rejection objects with a string type.');
    parsed.push(reason);
  }
  const [first, ...rest] = parsed;
  if (!first) throw new Error('reject(...) requires a nonempty array of rejection objects with a string type.');
  return {
    reject: [first, ...rest]
  };
}
function isRejection(value) {
  return !!value && typeof value === 'object' && 'reject' in value;
}
function assertRejectionResult(value, schemas) {
  reject(value.reject);
  if (['target', 'context', 'input', 'reenter'].some(key => key in value)) {
    throw new Error('A rejection cannot include a target, context, input, or reenter.');
  }
  if (!schemas) return;
  for (const reason of value.reject) {
    const schema = schemas[reason.type];
    if (!schema) throw new Error(`Unknown rejection type "${reason.type}".`);
    const {
      type: _type,
      ...payload
    } = reason;
    const result = schema['~standard'].validate(payload);
    if ('then' in result) {
      void Promise.resolve(result).catch(() => {});
      throw new Error('Rejection schemas must be synchronous.');
    }
    if (result.issues) throw new Error(`Invalid rejection "${reason.type}": ${result.issues.map(issue => issue.message).join(', ')}`);
  }
}

/**
 * Returns an event that represents an implicit event that is sent after the
 * specified `delay`.
 *
 * @param delayRef The delay in milliseconds
 * @param id The state node ID where this event is handled
 */
function createAfterEvent(delayRef, id) {
  return {
    type: 'xstate.after',
    delay: delayRef,
    stateId: id
  };
}

/**
 * Returns an event that represents an implicit state-level timeout. Fired when
 * a state's `timeout` duration elapses without the state being exited.
 *
 * @param id The state node ID where this timeout is configured
 */
function createTimeoutEvent(id) {
  return {
    type: 'xstate.timeout.state',
    stateId: id
  };
}

/**
 * Returns an event that represents an implicit invoke-level timeout. Fired when
 * an invoked actor has not completed within its `timeout` duration.
 *
 * @param invokeId The invoked actor's ID
 */
function createInvokeTimeoutEvent(invokeId, sessionId) {
  return {
    type: 'xstate.timeout.actor',
    actorId: invokeId,
    sessionId
  };
}

/**
 * Returns an event that represents that a final state node has been reached in
 * the parent state node.
 *
 * @param id The final state node's parent state node `id`
 * @param output The data to pass into the event
 */
function createDoneStateEvent(id, output) {
  return {
    type: 'xstate.done.state',
    stateId: id,
    output
  };
}

/**
 * Returns an event that represents that an invoked service has terminated.
 *
 * An invoked service is terminated when it has reached a top-level final state
 * node, but not when it is canceled.
 *
 * @param invokeId The invoked service ID
 * @param output The data to pass into the event
 * @param sessionId The unique session ID of the completed actor
 */
function createDoneActorEvent(invokeId, output, sessionId) {
  return {
    type: 'xstate.done.actor',
    output,
    actorId: invokeId,
    sessionId
  };
}
function createErrorActorEvent(id, error, sessionId) {
  return {
    type: 'xstate.error.actor',
    error,
    actorId: id,
    sessionId
  };
}
function createErrorPlatformEvent(kind, error) {
  return {
    type: `xstate.error.${kind}`,
    error
  };
}
function createInitEvent(input) {
  return {
    type: XSTATE_INIT,
    input
  };
}

/** @public */
function matchesState(parentStateId, childStateId) {
  const parentStateValue = toStateValue(parentStateId);
  const childStateValue = toStateValue(childStateId);
  if (typeof childStateValue === 'string') {
    if (typeof parentStateValue === 'string') {
      return childStateValue === parentStateValue;
    }

    // Parent more specific than child
    return false;
  }
  if (typeof parentStateValue === 'string') {
    return parentStateValue in childStateValue;
  }
  return Object.keys(parentStateValue).every(key => {
    if (!(key in childStateValue)) {
      return false;
    }
    return matchesState(parentStateValue[key], childStateValue[key]);
  });
}

/**
 * @internal Throws when a user source name (action, guard, actor or delay)
 * enters the `xstate.` / `@xstate.` namespaces, which are reserved for
 * built-in events, effects and source keys.
 */
function assertUnreservedSourceName(kind, name) {
  if (name.startsWith('xstate.') || name.startsWith('@xstate.')) {
    throw new Error(`Invalid ${kind} name '${name}': the 'xstate.' and '@xstate.' prefixes are reserved for built-in names.` );
  }
}

/** Whether a state key contains a `.` that is not escaped as `\\.`. */
function hasUnescapedDot(key) {
  for (let i = 0; i < key.length; i++) {
    if (key[i] === '\\') {
      i++;
    } else if (key[i] === '.') {
      return true;
    }
  }
  return false;
}
function toStatePath(stateId) {
  if (isArray(stateId)) {
    return stateId;
  }
  const result = [];
  let segment = '';
  for (let i = 0; i < stateId.length; i++) {
    const char = stateId.charCodeAt(i);
    switch (char) {
      // \
      case 92:
        // An escaped `.` stays escaped: `foo\\.bar` is one path segment, the
        // literal state key `'foo\\.bar'`. Other escapes consume the next
        // character.
        segment += stateId[i + 1] === '.' ? '\\.' : stateId[i + 1];
        // and skip over it
        i++;
        continue;
      // .
      case 46:
        result.push(segment);
        segment = '';
        continue;
    }
    segment += stateId[i];
  }
  result.push(segment);
  return result;
}
function toStateValue(stateValue) {
  if (isMachineSnapshot(stateValue)) {
    return stateValue.value;
  }
  if (typeof stateValue !== 'string') {
    return stateValue;
  }
  const statePath = toStatePath(stateValue);
  return pathToStateValue(statePath);
}

/** @internal */
function pathToStateValue(statePath) {
  if (statePath.length === 1) {
    return statePath[0];
  }
  const value = {};
  let marker = value;
  for (let i = 0; i < statePath.length - 1; i++) {
    if (i === statePath.length - 2) {
      marker[statePath[i]] = statePath[i + 1];
    } else {
      const previous = marker;
      marker = {};
      previous[statePath[i]] = marker;
    }
  }
  return value;
}
function mapValues(collection, iteratee) {
  const result = {};
  const collectionKeys = Object.keys(collection);
  for (let i = 0; i < collectionKeys.length; i++) {
    const key = collectionKeys[i];
    const value = iteratee(collection[key], key, collection, i);
    if (key === '__proto__') {
      Object.defineProperty(result, key, {
        value,
        enumerable: true,
        configurable: true,
        writable: true
      });
    } else {
      result[key] = value;
    }
  }
  return result;
}
function toArrayStrict(value) {
  if (isArray(value)) {
    return value;
  }
  return [value];
}
function toArray(value) {
  if (value === undefined) {
    return [];
  }
  return toArrayStrict(value);
}
function resolveOutput(mapper, context, event, self, input) {
  if (typeof mapper === 'function') {
    const outputMapper = mapper;
    const args = {
      context,
      event,
      output: getEventOutput(event),
      self,
      input
    };
    return outputMapper(args);
  }
  if (!!mapper && typeof mapper === 'object' && Object.values(mapper).some(val => typeof val === 'function')) {
    console.warn(`Dynamically mapping values to individual properties is deprecated. Use a single function that returns the mapped object instead.\nFound object containing properties whose values are possibly mapping functions: ${Object.entries(mapper).filter(([, value]) => typeof value === 'function').map(([key, value]) => `\n - ${key}: ${value.toString().replace(/\n\s*/g, '')}`).join('')}`);
  }
  return mapper;
}
function getEventOutput(event) {
  if (isDoneEvent(event)) {
    const doneEvent = event;
    return doneEvent.output;
  }
  return undefined;
}
function isDoneEvent(event) {
  return event.type === 'xstate.done.actor' || event.type === 'xstate.done.state';
}
function isArray(value) {
  return Array.isArray(value);
}
function isErrorEvent(event) {
  return event.type.startsWith('xstate.error.');
}

/**
 * Normalizes authored transitions to config objects. A bare string target is
 * rejected (the types and `machineFromJSON` reject it too): `name` and
 * `stateId` locate it in the error.
 */
function toTransitionConfigArray(configLike, name, stateId) {
  return toArrayStrict(configLike).map(transitionLike => {
    // Untyped (JS or JSON-parsed) configs can still contain a string.
    const value = transitionLike;
    if (typeof value === 'string') {
      throw new Error(`Transition for "${name}" in ${stateId ? `state "${stateId}"` : 'the root state'} is the string "${value}". Use { target: '${value}' }. The @xstate/codemod string-targets transform rewrites these.` );
    }
    if (typeof transitionLike === 'undefined') {
      return {
        target: undefined
      };
    }
    if (typeof transitionLike === 'function') {
      return {
        to: transitionLike
      };
    }
    return transitionLike;
  });
}
function normalizeTarget(target) {
  if (target === undefined || target === TARGETLESS_KEY) {
    return undefined;
  }
  return toArray(target);
}

/** @experimental Used by framework integrations; not part of the stable API. */
function toObserver(nextHandler, errorHandler, completionHandler) {
  const isObserver = typeof nextHandler === 'object';
  const self = isObserver ? nextHandler : undefined;
  return {
    next: (isObserver ? nextHandler.next : nextHandler)?.bind(self),
    error: (isObserver ? nextHandler.error : errorHandler)?.bind(self),
    complete: (isObserver ? nextHandler.complete : completionHandler)?.bind(self),
    ...(isObserver && nextHandler.passive ? {
      passive: true
    } : {})
  };
}

/**
 * Names a machine in messages: `machine 'shop'`, or `the machine` when it
 * has no id.
 */
function describeMachine(id) {
  return id ? `machine '${id}'` : 'the machine';
}

/** The implicit id of an invoke: `<stateId>:<index>`, e.g. `loading:0`. */
function createInvokeId(stateNodeId, index) {
  return `${stateNodeId}:${index}`;
}

/** Whether `value` looks like an actor ref (as persisted context detects them). */
function isActorRefLike(value) {
  return 'sessionId' in value && 'send' in value && 'ref' in value;
}

/**
 * Resolves the logic of a persisted child that has no source key: an inline
 * invoke, identified by its id among the invoke definitions of the active
 * state nodes.
 */
function resolveInvokedActorLogic(machine, nodes, childId) {
  const definitions = [];
  for (const node of nodes) {
    for (const definition of node.invoke) {
      if (definition.id === childId) {
        definitions.push(definition);
      }
    }
  }
  if (definitions.length !== 1) {
    throw new Error(`Unable to restore child actor '${childId}': it has no source key, and ${definitions.length ? 'several active states' : 'no active state'} of ${describeMachine(machine.id)} ${definitions.length ? 'invoke' : 'invokes'} it.` );
  }
  const logic = definitions[0].logic;
  if (typeof logic === 'string') {
    const registered = machine.sources.actors[logic];
    if (!registered) {
      throw new Error(`Unable to restore child actor '${childId}': child source '${logic}' is not provided in ${describeMachine(machine.id)}.` );
    }
    return registered;
  }
  if (typeof logic === 'function') {
    throw new Error(`Unable to restore child actor '${childId}': its invoke resolves \`src\` with a function that returned inline logic. Register the logic in \`actors\` and return its key so the child persists by source key.` );
  }
  return logic;
}

/**
 * Returns one event per transition of the active state nodes of `snapshot`,
 * including the internal events for invoked actors (`xstate.done.actor`,
 * `xstate.error.actor`) and delayed transitions (`xstate.after`). Graph
 * traversal sends these when the `events` option is not given.
 *
 * @public
 */
function getAllOwnEvents(snapshot) {
  const events = snapshot.nodes.flatMap(stateNode => [...stateNode.transitions.values()].flatMap(transitions => transitions.map(transition => {
    const event = {
      type: transition.eventType,
      ...transition.matches
    };
    if ('actorId' in event && (event.type === 'xstate.done.actor' || event.type === 'xstate.error.actor' || event.type === 'xstate.snapshot.actor' || event.type === 'xstate.timeout.actor')) {
      event.sessionId = snapshot.children[event.actorId]?.sessionId;
    }
    return event;
  })));
  return events.filter((event, index) => events.findIndex(candidate => {
    const keys = Object.keys(event);
    return keys.length === Object.keys(candidate).length && keys.every(key => Object.is(event[key], candidate[key]));
  }) === index);
}
function matchesEvent(event, pattern) {
  return Object.entries(pattern).every(([key, value]) => Object.is(event[key], value));
}

/**
 * Checks if an event type matches an event descriptor, supporting wildcards.
 * Event descriptors can be:
 *
 * - Exact matches: "event.type"
 * - Wildcard: "*"
 * - Partial matches: "event.*"
 *
 * @param eventType - The actual event type string
 * @param descriptor - The event descriptor to match against
 * @returns True if the event type matches the descriptor
 */
function matchesEventDescriptor(eventType, descriptor) {
  if (descriptor === eventType) {
    return true;
  }
  if (descriptor === WILDCARD) {
    return true;
  }
  if (!descriptor.endsWith('.*')) {
    return false;
  }
  if (/.*\*.+/.test(descriptor)) {
    console.warn(`Wildcards can only be the last token of an event descriptor (e.g., "event.*") or the entire event descriptor ("*"). Check the "${descriptor}" event.`);
  }
  const partialEventTokens = descriptor.split('.');
  const eventTokens = eventType.split('.');
  for (let tokenIndex = 0; tokenIndex < partialEventTokens.length; tokenIndex++) {
    const partialEventToken = partialEventTokens[tokenIndex];
    const eventToken = eventTokens[tokenIndex];
    if (partialEventToken === '*') {
      const isLastToken = tokenIndex === partialEventTokens.length - 1;
      if (!isLastToken) {
        console.warn(`Infix wildcards in transition events are not allowed. Check the "${descriptor}" transition.`);
      }
      return isLastToken;
    }
    if (partialEventToken !== eventToken) {
      return false;
    }
  }
  return true;
}

function assertSendToEvent(event) {
  if (typeof event === 'string') {
    throw new Error(// eslint-disable-next-line @typescript-eslint/restrict-template-expressions
    `Only event objects may be used with sendTo; use sendTo({ type: "${event}" }) instead` );
  }
}
const builtInActions = {
  // Actor refs are created while resolving the next snapshot. Starting is a
  // separate deferred effect so the returned list remains execution-complete.
  ['@xstate.spawn']: actor => {
    return actor.system.spawnActor(actor._parent, actor);
  },
  ['@xstate.start']: actor => {
    return actor.system.startActor(actor);
  },
  ['@xstate.raise']: (actorScope, event, options) => {
    return actorScope.system.scheduleTimer(actorScope.self, getTimerKey({
      id: options.id,
      seq: options.seq,
      event
    }), options?.delay ?? 0);
  },
  ['@xstate.sendTo']: (actorScope, actor, event, options) => {
    assertSendToEvent(event);
    if (options?.delay !== undefined) {
      return actorScope.system.scheduleTimer(actorScope.self, getTimerKey({
        id: options.id,
        seq: options.seq,
        event
      }), options?.delay ?? 0);
    } else {
      return actorScope.system._relay(actorScope.self, actor, event);
    }
  },
  ['@xstate.cancel']: (actorScope, key) => {
    return actorScope.system.cancelTimer(actorScope.self, key);
  },
  ['@xstate.stop']: (actorScope, actor) => {
    return actorScope.system.stopActor(actor);
  },
  ['@xstate.terminate']: (actor, termination) => {
    return actor.system.terminateActor(actor, termination);
  }
};

const sourceKeyCaches = new WeakMap();

/** @internal */
function resolveRegisteredActorSource(actors, logic) {
  let cache = sourceKeyCaches.get(actors);
  if (!cache) {
    cache = new Map();
    for (const key of Object.keys(actors)) {
      const registeredLogic = actors[key];
      // Several source keys may intentionally share one implementation. The
      // first key is its canonical persistence identity when spawning by the
      // raw logic value, which cannot retain which alias was used to access it.
      if (!cache.has(registeredLogic)) {
        cache.set(registeredLogic, key);
      }
    }
    sourceKeyCaches.set(actors, cache);
  }
  return cache.get(logic);
}

/** Static scheduling metadata on actor definitions, never on live actors. @internal */
const systemLogicMetadata = Symbol('xstate.systemLogicMetadata');

/** @internal */

const subscriptions = /* #__PURE__ */new WeakMap();
const XSTATE_ATTACHED_FORWARD = 'xstate.attached.forward';

/**
 * Internal factory for actor logic that attaches to another actor on start
 * (`enq.listen()` / `enq.subscribeTo()`) and detaches when stopped.
 */
function createAttachedLogic(attach,
/**
 * Names the logic so its generated actor ids get their own prefix, out of
 * the id space that user sources allocate from.
 */
id) {
  const initialTransition = (input, _) => [{
    status: 'active',
    output: undefined,
    error: undefined,
    input
  }, []];
  const logic = {
    id,
    start: (state, {
      self,
      system
    }) => {
      // Don't attach if the target doesn't exist or is stopped.
      const target = state.input.actor;
      if (!target || target.getSnapshot().status === 'stopped') {
        return;
      }
      const subscription = attach(state.input, {
        self,
        system
      });
      if (!subscription) {
        return;
      }

      // Attached actors are not registered as children (their `input` holds
      // non-serializable function mappers), so a parent stop does not cascade
      // to them. Subscribe to the parent and tear down when it stops/errors,
      // so the subscription never relays to a stopped parent or leaks the
      // source subscription.
      let parentSubscription;
      let torndown = false;
      const teardown = () => {
        if (torndown) {
          return;
        }
        torndown = true;
        subscription.unsubscribe();
        parentSubscription?.unsubscribe();
      };
      const parent = self._parent;
      if (parent) {
        parentSubscription = parent.subscribe({
          complete: teardown,
          error: teardown
        });
      }
      subscriptions.set(self, {
        unsubscribe: teardown
      });
    },
    transition: (state, event, scope) => {
      const self = scope.self;
      if (event.type === XSTATE_ATTACHED_FORWARD) {
        return [state, state.status === 'active' && self._parent ? [createSendToEffect(scope, self._parent, event.event)] : []];
      }
      if (event.type === XSTATE_STOP) {
        subscriptions.get(self)?.unsubscribe();
        subscriptions.delete(self);
        return [{
          ...state,
          status: 'stopped',
          error: undefined
        }, []];
      }
      return [state, []];
    },
    initialTransition,
    getInitialSnapshot: (actorScope, input) => initialTransition(input)[0],
    getPersistedSnapshot: snapshot => snapshot,
    restoreSnapshot: snapshot => snapshot,
    isInternalEventType: eventType => eventType === XSTATE_ATTACHED_FORWARD
  };
  Object.defineProperty(logic, systemLogicMetadata, {
    value: {
      kind: id
    }
  });
  return logic;
}

/**
 * Relays a mapped event to the attached actor's parent, unless the attached
 * actor has been stopped (the mapper is not called in that case).
 */
function relayMappedToParent(self, system, getEvent) {
  if (self.getSnapshot().status === 'stopped' || !self._parent) {
    return;
  }
  system._relay(self, self, {
    type: XSTATE_ATTACHED_FORWARD,
    event: getEvent()
  });
}

/** @public */

/** @public */

/** @public */

/** @public */

/**
 * Creates actor logic for listening to emitted events from another actor. Used
 * internally by `enq.listen()`.
 *
 * @public
 */
function createListenerLogic() {
  return createAttachedLogic(({
    actor,
    eventType,
    mapper
  }, {
    self,
    system
  }) => {
    // Determine the subscription type:
    // - For exact matches or '*', subscribe directly
    // - For partial wildcards ('data.*'), subscribe to '*' and filter
    const isPartialWildcard = eventType !== '*' && eventType.endsWith('.*');
    return actor.on(isPartialWildcard ? '*' : eventType, emittedEvent => {
      if (isPartialWildcard && !matchesEventDescriptor(emittedEvent.type, eventType)) {
        return;
      }
      relayMappedToParent(self, system, () => mapper(emittedEvent));
    });
  }, '@xstate.listener');
}

/** @internal The logic of helper actors created by `enq.listen()`. */
const listenerLogic = /* #__PURE__ */createListenerLogic();

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/**
 * Creates actor logic for subscribing to lifecycle events (done/error/snapshot)
 * from another actor. Used internally by `enq.subscribeTo()`.
 *
 * @public
 */
function createSubscriptionLogic() {
  return createAttachedLogic(({
    actor,
    mappers
  }, {
    self,
    system
  }) => {
    const {
      done,
      error,
      snapshot: onSnapshot
    } = mappers;
    return actor.subscribe({
      next: snapshot => {
        if (snapshot.status === 'done' && done) {
          relayMappedToParent(self, system, () => done(snapshot.output));
        } else if (snapshot.status === 'error' && error) {
          relayMappedToParent(self, system, () => error(snapshot.error));
        } else if (snapshot.status === 'active' && onSnapshot) {
          relayMappedToParent(self, system, () => onSnapshot(snapshot));
        }
      },
      error: err => {
        if (error) {
          relayMappedToParent(self, system, () => error(err));
        }
      },
      complete: () => {
        // Actor completed without output (stopped); no action needed
      }
    });
  }, '@xstate.subscription');
}

/** @internal The logic of helper actors created by `enq.subscribeTo()`. */
const subscriptionLogic = /* #__PURE__ */createSubscriptionLogic();

const selectionFrames = [];
const transitionEffectSignal = new Error('Transition effect');
function protectSelectionRelay(target) {
  let matched = false;
  let abort = false;
  for (const frame of selectionFrames) {
    if (frame.parent === target) {
      frame.requiresReevaluation = true;
      matched = true;
      abort ||= frame.mode === 'abort';
    }
  }
  if (abort) {
    throw transitionEffectSignal;
  }
  return matched;
}
function beginTransitionSelection(parent, mode = 'abort') {
  const frame = {
    mode,
    parent,
    requiresReevaluation: false
  };
  selectionFrames.push(frame);
  return {
    frame,
    close() {
      selectionFrames.pop();
    }
  };
}

/**
 * This function makes sure that unhandled errors are thrown in a separate
 * macrotask. It allows those errors to be detected by global error handlers and
 * reported to bug tracking services without interrupting our own stack of
 * execution.
 *
 * @param err Error to be thrown
 */
function reportUnhandledError(err) {
  setTimeout(() => {
    throw err;
  });
}

/**
 * The inspection of the durable execution whose transition is running. A
 * durable execution installs it for the duration of each of its transitions:
 *
 * - Snapshot systems created while it is installed belong to the execution, so
 *   they forward inspection to their base system instead of stubbing it out.
 * - Runtime systems constructed while it is installed and active are handed
 *   to `attach`, so creation-time inspection events (the root actor's own
 *   registration, actors spawned during the first transition) can be observed.
 * - `isActive` tells the pure-transition path whether the execution has
 *   observers; when it has none, no inspection event is built.
 *
 * @internal
 */

let ambientInspection;

/**
 * Whether the running durable execution has inspection observers.
 *
 * @internal
 */
function isAmbientInspectionActive() {
  return ambientInspection?.isActive() ?? false;
}

/** @internal */
function attachAmbientInspector(system) {
  if (ambientInspection?.isActive()) {
    ambientInspection.attach(system);
  }
}

/** @internal */
function getAmbientInspection() {
  return ambientInspection;
}

/**
 * Runs `fn` as a transition of the durable execution that owns `inspection`,
 * or outside any durable execution when `inspection` is `undefined`.
 *
 * @internal
 */
function withSystemInspector(inspection, fn) {
  const previous = ambientInspection;
  ambientInspection = inspection;
  try {
    return fn();
  } finally {
    ambientInspection = previous;
  }
}

/** Snapshot-scoped actor identity and system view. @internal */

// Each view's execution system and whether it forwards inspection. Views
// never chain: they all inherit from the execution system directly.
const snapshotSystemViews = new WeakMap();
// Facilities owned by the execution rather than by one snapshot's view. A view
// reads and writes them on the execution system, so timers, listeners and the
// runtime installed through any snapshot are visible through every other.
const executionFacilities = ['runtime', '_timerMap', '_rejectionListeners', '_inspectionObservers', '_emissionListeners'];
// The durable execution that owns each execution system.
/** A durable execution, as the owner of the views its transitions create. @internal */

const executionOwners = new WeakMap();
let ambientExecutionOwner;
const snapshotActorRefs = new WeakMap();
const lazySnapshotActorRefs = new WeakMap();
const emptyKeyedActors = new Map();
function copyRegisteredActors(system, state) {
  if (state) {
    const children = new Map(state.children);
    if (state.root?.sessionId) {
      children.set(state.root.sessionId, state.root);
    }
    return children;
  }
  return new Map(system.children);
}
function captureRegisteredActors(system) {
  const root = system._getRootActor?.();
  const peekedChildren = system._peekChildren?.();
  if (!root && !peekedChildren) {
    if (system._getRootActor && system._peekChildren) {
      return {};
    }
    const children = new Map(system.children);
    return children.size ? {
      children
    } : {};
  }
  if (!peekedChildren?.size) {
    return root ? {
      root
    } : {};
  }
  return {
    children: new Map(system.children)
  };
}
function getKeyedActors(system) {
  const peek = system._peekKeyedActors;
  if (peek) {
    return peek.call(system) ?? emptyKeyedActors;
  }
  return system.keyedActors;
}

/** Marks topology or persisted runtime state as changed. @internal */
function markSystemSnapshotDirty(system) {
  system._snapshotVersion++;
}
function getSystemSnapshotVersion(system) {
  return system._snapshotVersion;
}
function getSnapshotChildren(snapshot) {
  return 'children' in snapshot && snapshot.children ? snapshot.children : {};
}

/**
 * Creates the isolated receptionist/id view used by a pure branch. Scheduling,
 * relaying and clocks remain delegated to the snapshot's execution system.
 *
 * @internal
 */
function createSnapshotSystem(baseSystem, children, baseState, owner) {
  const baseView = snapshotSystemViews.get(baseSystem);
  const baseExecutionSystem = baseView?.executionSystem ?? baseSystem;
  // The runtime system under every view. A view runs its methods against the
  // execution system's facilities.
  const rootSystem = baseView?.rootSystem ?? baseSystem;
  const forks = owner !== undefined && executionOwners.get(baseExecutionSystem) !== owner;
  // A view an execution owns reports to that execution's inspector.
  const ambient = getAmbientInspection();
  const inspection = owner?.inspection ?? (ambient && (baseView ? baseView.inspection : ambient));
  const registeredActors = copyRegisteredActors(baseSystem, baseState);
  const keyedActors = new Map(baseState?.keyedActors ?? getKeyedActors(baseSystem));
  const reverseKeyedActors = new WeakMap();
  // The view's execution system; adoption can make the view its own.
  const execution = () => snapshotSystemViews.get(system).executionSystem;
  const forwards = () => {
    const inspection = snapshotSystemViews.get(system).inspection;
    return inspection !== undefined && (getAmbientInspection() !== inspection || inspection.isActive());
  };
  const system = Object.assign(Object.create(baseExecutionSystem), {
    children: registeredActors,
    keyedActors,
    reverseKeyedActors,
    _snapshot: {
      ...(baseState?.snapshot ?? baseSystem._snapshot)
    },
    _snapshotVersion: baseState?.sourceVersion ?? baseSystem._snapshotVersion,
    _register: (sessionId, actor) => {
      registeredActors.set(sessionId, actor);
      markSystemSnapshotDirty(system);
      return sessionId;
    },
    _unregister: actor => {
      if (actor.sessionId) {
        registeredActors.delete(actor.sessionId);
      }
      const registryKey = reverseKeyedActors.get(actor);
      if (registryKey !== undefined && keyedActors.get(registryKey) === actor) {
        keyedActors.delete(registryKey);
      }
      reverseKeyedActors.delete(actor);
      markSystemSnapshotDirty(system);
    },
    _set: (registryKey, actor) => {
      const existing = keyedActors.get(registryKey);
      if (existing && existing !== actor) {
        throw new Error(`Actor with registry key '${String(registryKey)}' already exists.` );
      }
      keyedActors.set(registryKey, actor);
      reverseKeyedActors.set(actor, registryKey);
      markSystemSnapshotDirty(system);
    },
    get: registryKey => keyedActors.get(registryKey),
    getAll: () => Object.fromEntries(keyedActors),
    onEmitted: listener => rootSystem.onEmitted.call(execution(), listener),
    _notifyEmitted: (actorRef, event) => rootSystem._notifyEmitted.call(execution(), actorRef, event),
    // Pure transition resolution must not leak topology inspection events
    // into a live runtime system — planning branches stay silent. The one
    // exception is a durable execution's own transitions (marked by the
    // ambient inspector at creation time): there the pure path IS the
    // execution, so inspection forwards to the execution system's observers.
    _hasInspectionObservers: () => forwards() && (rootSystem._hasInspectionObservers?.call(execution()) ?? false),
    _sendInspectionEvent: event => {
      if (forwards()) {
        rootSystem._sendInspectionEvent.call(execution(), event);
      }
    }
  });
  const executionSystem = forks ? system : baseExecutionSystem;
  if (forks) {
    forkFacilities(system, baseExecutionSystem, owner);
  } else {
    for (const key of executionFacilities) {
      Object.defineProperty(system, key, {
        configurable: true,
        get: () => execution()[key],
        set: value => {
          execution()[key] = value;
        }
      });
    }
  }
  snapshotSystemViews.set(system, {
    executionSystem,
    rootSystem,
    inspection
  });
  if (forks) {
    owner.inspection.attach(system);
  }
  for (const [registryKey, actor] of keyedActors) {
    if (!actor) {
      continue;
    }
    reverseKeyedActors.set(actor, registryKey);
  }
  for (const actor of Object.values(children)) {
    if (!actor) {
      continue;
    }
    if (actor.sessionId) {
      registeredActors.set(actor.sessionId, actor);
    }
    const registryKey = actor.registryKey;
    if (registryKey) {
      keyedActors.set(registryKey, actor);
      reverseKeyedActors.set(actor, registryKey);
    }
  }
  return system;
}

/** Returns the system that owns a snapshot view's observers. @internal */
function getInspectionBaseSystem(system) {
  return snapshotSystemViews.get(system)?.executionSystem ?? system;
}

/**
 * Makes `system` the execution system of `owner`, a new incarnation: it gets
 * the owner's runtime and the pending timers it saw, and starts with no
 * listeners or inspectors, so nothing registered on another execution
 * observes it.
 */
function forkFacilities(system, from, owner) {
  const timers = from._timerMap;
  for (const key of executionFacilities) {
    Object.defineProperty(system, key, {
      configurable: true,
      writable: true,
      value: key === 'runtime' ? owner.runtime : key === '_timerMap' && timers ? {
        ...timers
      } : undefined
    });
  }
  executionOwners.set(system, owner);
}

/**
 * Makes `owner` own `system` before it installs its runtime there, and
 * returns whether it does. An unowned view forks in place, so the install
 * never reaches the system it was derived from. A system another execution
 * owns is left alone.
 *
 * @internal
 */
function adoptSystem(system, owner) {
  const view = snapshotSystemViews.get(system);
  const current = executionOwners.get(view?.executionSystem ?? system);
  if (current === owner) {
    if (view) {
      view.inspection = owner.inspection;
    }
    return true;
  }
  // A system another execution owns stays with it.
  if (current) {
    return false;
  }
  if (!view) {
    executionOwners.set(system, owner);
    return true;
  }
  forkFacilities(system, view.executionSystem, owner);
  view.executionSystem = system;
  view.inspection = owner.inspection;
  owner.inspection.attach(system);
  return true;
}

/**
 * Runs `fn` as a transition of `owner`. A view it derives from a system the
 * owner does not own forks into the owner's own execution system.
 *
 * @internal
 */
function withExecutionOwner(owner, fn) {
  const previous = ambientExecutionOwner;
  ambientExecutionOwner = owner;
  try {
    return fn();
  } finally {
    ambientExecutionOwner = previous;
  }
}

/** Hands the ambient owner to the first scope that asks for it. @internal */
function takeExecutionOwner() {
  const owner = ambientExecutionOwner;
  ambientExecutionOwner = undefined;
  return owner;
}

/** Returns the actor identity associated with a transition snapshot. @internal */
function getSnapshotActorRef(snapshot) {
  const existing = snapshotActorRefs.get(snapshot);
  if (existing) {
    return existing;
  }
  const create = lazySnapshotActorRefs.get(snapshot);
  if (!create) {
    return undefined;
  }
  const created = create();
  snapshotActorRefs.set(snapshot, created);
  lazySnapshotActorRefs.delete(snapshot);
  return created;
}

/** Reads an already materialized snapshot association without creating one. @internal */
function peekSnapshotActorRef(snapshot) {
  return snapshotActorRefs.get(snapshot);
}

/** Returns the existing identity provider without resolving it. @internal */
function getSnapshotActorRefProvider(snapshot) {
  const existing = snapshotActorRefs.get(snapshot);
  return existing ? () => existing : lazySnapshotActorRefs.get(snapshot);
}

/** Defers actor/system identity allocation until a snapshot capability is used. @internal */
function setLazySnapshotActorRef(snapshot, create) {
  snapshotActorRefs.delete(snapshot);
  lazySnapshotActorRefs.set(snapshot, create);
}

/**
 * Copies an internal actor association without rebuilding its system view.
 *
 * @internal
 */
function copySnapshotActorRef(source, target) {
  const ref = snapshotActorRefs.get(source);
  if (ref) {
    snapshotActorRefs.set(target, ref);
    return true;
  }
  const create = lazySnapshotActorRefs.get(source);
  if (create) {
    lazySnapshotActorRefs.set(target, create);
    return true;
  }
  return false;
}

/** Refreshes the only topology change made by an otherwise idle root start. */
function refreshSnapshotActorRefRoot(snapshot, actor, system) {
  const ref = snapshotActorRefs.get(snapshot);
  const sourceVersion = getSystemSnapshotVersion(system);
  if (ref?.actor !== actor || ref.systemState.sourceSystem !== system || ref.systemState.sourceVersion + 1 !== sourceVersion || system._getRootActor?.() !== actor || system._peekChildren?.()) {
    return false;
  }
  ref.systemState.root = actor;
  ref.systemState.sourceVersion = sourceVersion;
  return true;
}

/**
 * Associates a transition snapshot with an actor and an immutable system view.
 * The internal association is excluded from enumeration and persistence.
 *
 * @internal
 */
function setSnapshotActorRef(snapshot, actor, baseSystem = actor.system, previousSnapshot) {
  lazySnapshotActorRefs.delete(snapshot);
  const sourceVersion = getSystemSnapshotVersion(baseSystem);
  const previousRef = previousSnapshot ? getSnapshotActorRef(previousSnapshot) : undefined;
  const reusableRef = previousRef?.actor === actor ? previousRef : getSnapshotActorRef(snapshot);
  if (reusableRef?.actor === actor && reusableRef.systemState.sourceSystem === baseSystem && reusableRef.systemState.sourceVersion === sourceVersion) {
    snapshotActorRefs.set(snapshot, reusableRef);
    return;
  }
  const capturedActors = captureRegisteredActors(baseSystem);
  let children = capturedActors.children;
  const baseKeyedActors = getKeyedActors(baseSystem);
  let keyedActors = baseKeyedActors.size ? new Map(baseKeyedActors) : emptyKeyedActors;
  for (const child of Object.values(getSnapshotChildren(snapshot))) {
    if (!child) {
      continue;
    }
    if (child.sessionId) {
      (children ??= new Map()).set(child.sessionId, child);
    }
    const registryKey = child.registryKey;
    if (registryKey) {
      if (keyedActors === emptyKeyedActors) {
        keyedActors = new Map();
      }
      keyedActors.set(registryKey, child);
    }
  }
  snapshotActorRefs.set(snapshot, {
    actor,
    systemState: {
      ...capturedActors,
      children,
      keyedActors,
      snapshot: {
        ...baseSystem._snapshot
      },
      sourceSystem: baseSystem,
      sourceVersion
    }
  });
}

let executionIdPrefix;
let nextExecutionId = 0;
function createExecutionIdPrefix() {
  let crypto;
  try {
    crypto = globalThis.crypto;
  } catch {
    // Use the process-local fallback below.
  }
  if (crypto?.getRandomValues) {
    try {
      const values = new Uint32Array(4);
      crypto.getRandomValues(values);
      return Array.from(values, value => value.toString(36).padStart(7, '0')).join('');
    } catch {
      // Try randomUUID next.
    }
  }
  if (crypto?.randomUUID) {
    try {
      return crypto.randomUUID().replaceAll('-', '');
    } catch {
      // Use the process-local fallback below.
    }
  }
  return `xstate-${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}`;
}
function createExecutionId() {
  executionIdPrefix ??= createExecutionIdPrefix();
  return `${executionIdPrefix}:${(nextExecutionId++).toString(36)}`;
}

/**
 * The identity a durable execution pins on every system its transitions
 * create. Shared across all transitions (and replays) of one execution, so
 * session ids become a deterministic function of actor-creation order:
 * `<executionId>:0`, `<executionId>:1`, … A replayed execution re-creates
 * the same session ids, so journaled completion events (which carry the
 * producing incarnation's `sessionId`) still match the children the replay
 * re-creates.
 */

let ambientExecutionIdentity;

/** @internal Runs `fn` with systems it creates pinned to `identity`. */
function withExecutionIdentity(identity, fn) {
  if (!identity) {
    return fn();
  }
  const previous = ambientExecutionIdentity;
  ambientExecutionIdentity = identity;
  try {
    return fn();
  } finally {
    ambientExecutionIdentity = previous;
  }
}

/**
 * Derives the deterministic id prefix for a generated actor id from its actor
 * source: the registered source key when the source is a string, the logic's
 * own `id` otherwise, with `x` as the last-resort prefix.
 *
 * @internal
 */
function getActorIdPrefix(src) {
  if (typeof src === 'string') {
    return src;
  }
  const logicId = src?.id;
  // Only named logic earns a named id prefix; machines without an id have
  // the empty id.
  return typeof logicId === 'string' && logicId.length ? logicId : 'x';
}

/**
 * Encodes one actor id as an address segment. `/` separates segments, so it
 * is percent-encoded, and the escape character `%` is escaped first so the
 * encoding stays injective: the ids 'a/b' and 'a%2Fb' must not produce the
 * same address.
 *
 * @internal
 */
function encodeAddressSegment(id) {
  return id.includes('/') || id.includes('%') ? id.replaceAll('%', '%25').replaceAll('/', '%2F') : id;
}

/**
 * Parses a generated-shaped actor id (`prefix:<n>`). This single definition is
 * the determinism contract for id reservation: live allocation, replay, and
 * restore must all agree on what counts as generated-shaped. Deliberately
 * broader than ids a generated allocation could produce — over-reserving
 * skips numbers, which is harmless, while under-reserving could collide.
 *
 * @internal
 */
function parseGeneratedActorId(id) {
  const separator = id.lastIndexOf(':');
  if (separator <= 0 || separator === id.length - 1) {
    return undefined;
  }
  const index = Number(id.slice(separator + 1));
  return Number.isSafeInteger(index) && index >= 0 ? {
    prefix: id.slice(0, separator),
    index
  } : undefined;
}

/**
 * The id (and address root segment) of the first parentless actor of a logic:
 * the logic's own name, or `x:0` for anonymous logic.
 *
 * @internal
 */
function getRootActorId(src) {
  const prefix = getActorIdPrefix(src);
  return prefix === 'x' ? 'x:0' : prefix;
}
function getActorIdCounterKey(parent, prefix) {
  return `${parent ? parent.address : ''}|${prefix}`;
}
function bumpActorIdCounter(system, counterKey, next) {
  const counters = system._snapshot._nextActorIds;
  if ((counters[counterKey] ?? 0) >= next) {
    return;
  }
  // Copy-on-write: snapshot systems share this record by shallow `_snapshot`
  // copies, so branches must not observe each other's allocations.
  system._snapshot._nextActorIds = {
    ...counters,
    [counterKey]: next
  };
  markSystemSnapshotDirty(system);
}

/** @internal */
function resolveActorId(system, requestedId, options) {
  if (requestedId !== undefined) {
    const generated = parseGeneratedActorId(requestedId);
    if (generated) {
      bumpActorIdCounter(system, getActorIdCounterKey(options?.parent, generated.prefix), generated.index + 1);
    } else if (!options?.parent) {
      // Reserve a restored root's bare name so a later parentless actor of
      // the same logic in this system numbers past it.
      bumpActorIdCounter(system, getActorIdCounterKey(undefined, requestedId), 1);
    }
    return requestedId;
  }
  const prefix = getActorIdPrefix(options?.src);
  const counterKey = getActorIdCounterKey(options?.parent, prefix);
  const counter = system._snapshot._nextActorIds[counterKey] ?? 0;
  bumpActorIdCounter(system, counterKey, counter + 1);
  // The first parentless actor of a logic gets the logic's own name; later
  // parentless actors of the same logic in a shared system get numbered so
  // addresses stay unique.
  return !options?.parent && prefix !== 'x' && counter === 0 ? prefix : `${prefix}:${counter}`;
}

/** @internal */
function bookSessionId(system) {
  return `${system._identity.executionId}:${system._identity.nextSessionId++}`;
}

/**
 * Runtime operations used to execute effects.
 *
 * XState calculates pure transitions; a runtime executes their effects. The
 * built-in local runtime is one implementation at the same level as any
 * other: install a different one via `system.runtime` (for durable hosts,
 * through `createDurable`'s adapter runtime operations).
 */
/**
 * Why an event was not delivered: `'invalidEvent'` (payload failed its
 * declared schema), `'internalEvent'` (an internal event type sent from
 * outside its owning actor), `'stopped'` (the target actor already stopped)
 * or `'missingTarget'` (`enq.sendTo` received an undefined ref, an unknown
 * child id, or the `parent` of a root actor). Hosts may report additional
 * reasons.
 *
 * @public
 */

/**
 * Extra detail attached to a dead letter.
 *
 * @public
 */

/**
 * Describes an event that was rejected at the delivery boundary instead of
 * being delivered to its target actor (a dead letter).
 *
 * @public
 */

/** @public */

/** @experimental */

/** @internal Every operation of `ActorSystemRuntime`, for runtime wrappers. */
const RUNTIME_OPERATIONS = ['spawnActor', 'startActor', 'stopActor', 'terminateActor', 'emitEvent', 'scheduleTimer', 'cancelTimer', 'cancelAllTimers', 'deadLetter'
// `runLogic`, `runStep` and `sendEvent` are deliberately absent: durable
// executions wire them separately, since logic bodies and steps await
// other runtime operations and root-addressed sends are captured per
// batch.
];
const emptyScheduledTimers = Object.freeze({});
function createScheduledTimerId(actor, key) {
  return getScheduledTimerKey(actor, key);
}
function findLogicalTimer(source, key) {
  return source.getSnapshot()?.timers?.find(timer => matchesTimerKey(timer, key));
}

/** @public */

/** @public */

// These optional lazy fields intentionally have no emitted initializers.
// oxlint-disable-next-line typescript/no-unsafe-declaration-merging

class RuntimeSystem {
  get children() {
    const children = this._children ??= new Map();
    if (this._getRootActor()) {
      children.set(this._rootActor.sessionId, this._rootActor);
    }
    return children;
  }
  set children(children) {
    this._children = children;
  }
  _getRootActor() {
    return this._rootActor._isRunning() ? this._rootActor : undefined;
  }
  _peekChildren() {
    return this._children;
  }
  get keyedActors() {
    return this._keyedActors ??= new Map();
  }
  set keyedActors(actors) {
    this._keyedActors = actors;
  }
  get reverseKeyedActors() {
    return this._reverseKeyedActors ??= new WeakMap();
  }
  set reverseKeyedActors(actors) {
    this._reverseKeyedActors = actors;
  }

  /** @internal Avoids materializing the receptionist for empty systems. */
  _peekKeyedActors() {
    return this._keyedActors;
  }
  constructor(_rootActor, options) {
    this._rootActor = _rootActor;
    this._identity = ambientExecutionIdentity ?? {
      executionId: createExecutionId(),
      nextSessionId: 0
    };
    this._snapshot = void 0;
    this._snapshotVersion = 0;
    this.scheduler = this;
    this._clock = void 0;
    this._logger = void 0;
    this.createActorRef = void 0;
    this.initializeActorRef = void 0;
    this.discardActorRef = void 0;
    this._clock = options.clock;
    this._logger = options.logger;
    this.createActorRef = options.createActorRef;
    this.initializeActorRef = options.initializeActorRef;
    this.discardActorRef = options.discardActorRef;
    attachAmbientInspector(this);
    this._snapshot = {
      _scheduledTimers: emptyScheduledTimers,
      // System-level counters are process-local backstops; per-actor
      // counters persist on each machine snapshot, and restored explicit ids
      // reserve their numbering here via `resolveActorId`.
      _nextActorIds: {}
    };
  }

  // Records a send on the *sender's* transition for the `sent[]` inspection
  // facet. Captures the send when it is initiated (including delayed sends that
  // may never deliver), keyed to the source actor's in-flight transition.
  // A send made with no transition in flight (a callback's `sendBack`, a value
  // an observable relays to its parent) is not recorded: no transition reports
  // it, so it would be held until the source's next transition, or for as long
  // as the source lives if it never makes one.
  _recordSent(source, target, event, delay, id) {
    if (!this._inspectionObservers?.size || !source) {
      return;
    }
    const inspectionSource = source;
    if (!inspectionSource._inTransition) {
      return;
    }
    const collected = inspectionSource._collectedSent ??= [];
    collected.push({
      targetRef: target,
      targetId: target.id,
      event,
      delay,
      id
    });
  }
  schedule(source, key, delay) {
    const scheduledTimerId = createScheduledTimerId(source, key);
    if (this._timerMap?.[scheduledTimerId] !== undefined) {
      this.cancel(source, key);
    }
    const timer = findLogicalTimer(source, key);
    if (timer) {
      const target = timer.target === 'self' ? source : timer.target;
      this._recordSent(source, target, timer.event, delay, timer.id);
    }
    const scheduledAt = this._clock.now?.() ?? Date.now();
    const scheduledTimer = {
      source,
      delay,
      key,
      scheduledAt,
      dueAt: scheduledAt + delay
    };
    if (this._snapshot._scheduledTimers === emptyScheduledTimers) {
      this._snapshot._scheduledTimers = {};
    }
    this._snapshot._scheduledTimers[scheduledTimerId] = scheduledTimer;
    markSystemSnapshotDirty(this);
    const timeout = this._clock.setTimeout(() => {
      if (this._timerMap) {
        delete this._timerMap[scheduledTimerId];
      }
      delete this._snapshot._scheduledTimers[scheduledTimerId];
      markSystemSnapshotDirty(this);
      this._deliver(source, source, {
        type: XSTATE_TIMER,
        ...key
      });
    }, delay);
    (this._timerMap ??= {})[scheduledTimerId] = timeout;
  }
  cancel(source, key) {
    const scheduledTimerId = createScheduledTimerId(source, key);
    const timeout = this._timerMap?.[scheduledTimerId];
    if (this._timerMap) {
      delete this._timerMap[scheduledTimerId];
    }
    if (this._snapshot._scheduledTimers !== emptyScheduledTimers) {
      delete this._snapshot._scheduledTimers[scheduledTimerId];
    }
    markSystemSnapshotDirty(this);
    if (timeout !== undefined) {
      this._clock.clearTimeout(timeout);
    }
  }
  cancelAll(actor) {
    for (const scheduledTimerId in this._snapshot._scheduledTimers) {
      const scheduledTimer = this._snapshot._scheduledTimers[scheduledTimerId];
      if (scheduledTimer.source === actor) {
        this.cancel(actor, scheduledTimer.key);
      }
    }
  }

  // Delivers an event to the target actor. Used by both `_relay` (which also
  // records the send) and the scheduler's timer (which already recorded it).
  _deliver(source, target, event) {
    deliverEvent(source, target, event);
  }
  _register(sessionId, actor) {
    if (actor === this._rootActor) {
      this._children?.set(sessionId, actor);
    } else {
      (this._children ??= new Map()).set(sessionId, actor);
    }
    markSystemSnapshotDirty(this);
    return sessionId;
  }
  _getByAddress(address) {
    const root = this._getRootActor();
    if (root?.address === address) {
      return root;
    }
    for (const actor of this._children?.values() ?? []) {
      if (actor.address === address && actor._isRunning()) {
        return actor;
      }
    }
    return undefined;
  }
  _unregister(actor) {
    let changed;
    // Remote handles have no sessionId and are never in the session map;
    // their registry cleanup happens through the keyed-actor path below.
    if (actor === this._rootActor) {
      changed = this._getRootActor() !== undefined;
      changed = actor.sessionId !== undefined && (this._children?.delete(actor.sessionId) ?? false) || changed;
    } else {
      changed = actor.sessionId !== undefined && (this._children?.delete(actor.sessionId) ?? false);
    }
    const registryKey = this._reverseKeyedActors?.get(actor);
    if (registryKey !== undefined) {
      if (this._keyedActors?.get(registryKey) === actor) {
        this._keyedActors.delete(registryKey);
        changed = true;
      }
      this._reverseKeyedActors?.delete(actor);
    }
    if (changed) {
      markSystemSnapshotDirty(this);
    }
  }
  get(registryKey) {
    return this._keyedActors?.get(registryKey);
  }
  getAll() {
    return Object.fromEntries(this._keyedActors?.entries() ?? []);
  }
  _set(registryKey, actor) {
    const existing = this._keyedActors?.get(registryKey);
    if (existing && existing !== actor) {
      throw new Error(`Actor with registry key '${registryKey}' already exists.` );
    }
    (this._keyedActors ??= new Map()).set(registryKey, actor);
    (this._reverseKeyedActors ??= new WeakMap()).set(actor, registryKey);
    if (existing !== actor) {
      markSystemSnapshotDirty(this);
    }
  }
  inspect(observerOrFn) {
    const observer = toObserver(observerOrFn);
    (this._inspectionObservers ??= new Set()).add(observer);
    return {
      unsubscribe: () => {
        this._inspectionObservers?.delete(observer);
      }
    };
  }
  onRejectedEvent(listener) {
    // Wrap so the same function registered twice gets two subscriptions.
    const entry = rejection => listener(rejection);
    (this._rejectionListeners ??= new Set()).add(entry);
    return {
      unsubscribe: () => {
        this._rejectionListeners?.delete(entry);
      }
    };
  }
  onEmitted(listener) {
    const entry = emission => listener(emission);
    (this._emissionListeners ??= new Set()).add(entry);
    return {
      unsubscribe: () => {
        this._emissionListeners?.delete(entry);
      }
    };
  }
  _notifyEmitted(actorRef, event) {
    const listeners = this._emissionListeners;
    if (!listeners?.size) {
      return;
    }
    const emission = {
      actorRef,
      event
    };
    for (const listener of Array.from(listeners)) {
      try {
        listener(emission);
      } catch (err) {
        reportUnhandledError(err);
      }
    }
  }
  _hasInspectionObservers() {
    return !!this._inspectionObservers?.size;
  }
  _sendInspectionEvent(event) {
    if (!this._inspectionObservers?.size) {
      return;
    }
    const resolvedInspectionEvent = {
      ...event,
      rootId: this._rootActor.sessionId
    };
    this._inspectionObservers.forEach(observer => {
      try {
        observer.next?.(resolvedInspectionEvent);
      } catch (err) {
        reportUnhandledError(err);
      }
    });
  }

  // Unlike the other operations, spawn has no local work: local actors
  // register with the system when they are constructed, so this only
  // notifies a host runtime.
  spawnActor(source, actor) {
    return this.runtime?.spawnActor?.(source, actor);
  }
  startActor(actor) {
    const override = this.runtime?.startActor;
    if (override) {
      return override(actor);
    }
    actor.start();
  }
  stopActor(actor) {
    const override = this.runtime?.stopActor;
    if (override) {
      return override(actor);
    }
    stopActor(actor);
  }
  terminateActor(actor, termination) {
    const override = this.runtime?.terminateActor;
    if (override) {
      return override(actor, termination);
    }
    terminateActor(actor, termination);
  }
  sendEvent(source, target, event) {
    if (isSerializedActorRef(target)) {
      // A ref that went through JSON resolves by address to the live actor.
      // A host runtime may own actors this system cannot see, so an
      // unresolved address is its to route; locally it is a dead letter.
      const live = resolveSerializedActorRef(this, target);
      if (live) {
        target = live;
      } else if (
      // A live actor of another incarnation is stale locally; an
      // address this system cannot see may belong to a host runtime.
      this._getByAddress(target['@actor']) || !this.runtime?.sendEvent) {
        return this.deadLetter(source, undefined, event, 'missingTarget', {
          targetId: getAddressId(target['@actor']),
          error: createMissingAddressError(target)
        });
      }
    }
    if (rejectUndeliverableEvent(source, target, event)) {
      return;
    }
    // Record for the inspection `sent[]` facet regardless of which runtime
    // delivers, so host runtimes keep inspection parity.
    this._recordSent(source, target, event);
    const override = this.runtime?.sendEvent;
    if (override) {
      return override(source, target, event);
    }
    // Let the sender finish before its parent can stop and replace it.
    if (source && target === source._parent && '_deferDelivery' in source && typeof source._deferDelivery === 'function') {
      source._deferDelivery(() => this._deliver(source, target, event));
      return;
    }
    this._deliver(source, target, event);
  }
  emitEvent(source, event) {
    const override = this.runtime?.emitEvent;
    if (override) {
      return override(source, event);
    }
    source._emit(event);
  }
  deadLetter(source, target, event, reason, detail) {
    const listeners = this._rejectionListeners;
    if (listeners?.size) {
      const rejection = {
        event,
        targetRef: target,
        targetId: target?.id ?? detail?.targetId,
        sourceRef: source,
        eventOrigin: source ? 'actor' : 'external',
        reason,
        issues: detail?.issues,
        error: detail?.error
      };
      // Snapshot so listeners added or removed during delivery do not affect
      // this rejection.
      for (const listener of [...listeners]) {
        try {
          listener(rejection);
        } catch (err) {
          reportUnhandledError(err);
        }
      }
    }
    const override = this.runtime?.deadLetter;
    if (override) {
      return override(source, target, event, reason, detail);
    }
    {
      console.warn(target ? `Event "${event.type}" to actor "${target.id}" was not delivered (${reason}).` : `Actor "${source?.id}" sent event "${event.type}" to missing target ${detail?.targetId !== undefined ? `"${detail.targetId}"` : 'undefined'}; the event was not delivered (${reason}).`);
    }
  }
  runStep(actor, key, exec) {
    const override = this.runtime?.runStep;
    if (override) {
      return override(actor, key, exec);
    }
    return runStep(actor, key, exec);
  }
  runLogic(actor, exec) {
    const override = this.runtime?.runLogic;
    if (override) {
      return override(actor, exec);
    }
    return exec();
  }
  scheduleTimer(source, key, delay) {
    const override = this.runtime?.scheduleTimer;
    if (override) {
      // The local scheduler records delayed sends for inspection inside
      // `schedule`; keep that parity for host runtimes.
      const timer = findLogicalTimer(source, key);
      if (timer) {
        const target = timer.target === 'self' ? source : timer.target;
        this._recordSent(source, target, timer.event, delay, timer.id);
      }
      return override(source, key, delay);
    }
    this.schedule(source, key, delay);
  }
  cancelTimer(source, key) {
    const override = this.runtime?.cancelTimer;
    if (override) {
      return override(source, key);
    }
    this.cancel(source, key);
  }
  cancelAllTimers(source) {
    const override = this.runtime?.cancelAllTimers;
    if (override) {
      return override(source);
    }
    this.cancelAll(source);
  }
  _relay(source, target, event) {
    if (protectSelectionRelay(target)) {
      return;
    }
    // Returned so callers that can observe a host runtime's asynchronous
    // delivery do; the built-in runtime delivers synchronously.
    return this.sendEvent(source, target, event);
  }
  getSnapshot() {
    return {
      _scheduledTimers: {
        ...this._snapshot._scheduledTimers
      }
    };
  }
  start() {
    const scheduledTimers = this._snapshot._scheduledTimers;
    let resetScheduledTimers = true;
    for (const scheduledId in scheduledTimers) {
      if (resetScheduledTimers) {
        this._snapshot._scheduledTimers = {};
        resetScheduledTimers = false;
      }
      const {
        source,
        dueAt,
        key
      } = scheduledTimers[scheduledId];
      this.scheduleTimer(source, key, Math.max(0, dueAt - (this._clock.now?.() ?? Date.now())));
    }
  }
}

/** @internal */
function createRuntimeSystem(rootActor, options) {
  return new RuntimeSystem(rootActor, options);
}

function execCustomEffect() {
  const result = this.action?.(...this.args);
  {
    warnOnIgnoredEffectResult(this, result);
  }
  return result;
}
const warnedEffectResults = new WeakSet();

/**
 * A function passed to `enq(...)` runs as an effect after the transition is
 * computed, so a `{ context }` or `{ children }` it returns is never applied.
 * Development builds say so, once per function.
 */
function warnOnIgnoredEffectResult(effect, result) {
  if (!effect.action || result === null || typeof result !== 'object' || warnedEffectResults.has(effect.action)) {
    return;
  }
  const prototype = Object.getPrototypeOf(result);
  if (prototype !== Object.prototype && prototype !== null) {
    return;
  }
  const keys = ['context', 'children'].filter(key => key in result);
  if (!keys.length) {
    return;
  }
  warnedEffectResults.add(effect.action);
  console.warn(`Action "${effect.type || '(anonymous)'}" returned { ${keys.join(', ')} }, which is ignored: functions passed to enq(...) run as effects after the transition. Return the patch from the transition, entry or exit function instead; a named action can be called there directly and its result returned.`);
}
function execEmitEffect(runtime = this.source.system) {
  return publishEmittedEvent(this.source, this.event, runtime);
}

/** @internal Creates an emitted-event effect. */
function createEmitEffect(actorScope, event) {
  return {
    kind: 'emit',
    exec: execEmitEffect,
    type: event.type,
    source: actorScope.self,
    event,
    params: undefined,
    args: []
  };
}
function execDeadLetterEffect(runtime = (this.target ?? this.source).system) {
  return runtime.deadLetter(this.source, this.target, this.event, this.reason, this.detail);
}

/** @internal Creates a dead-letter effect for a boundary-rejected event. */
function createDeadLetterEffect(actorScope, source, event, reason, detail) {
  return {
    kind: 'builtin',
    type: '@xstate.deadLetter',
    exec: execDeadLetterEffect,
    source,
    target: actorScope.self,
    event,
    reason,
    detail,
    params: undefined,
    args: []
  };
}

/**
 * @internal Creates a dead-letter effect for an `enq.sendTo` whose target is
 * an undefined ref, an unknown child id, or the parent of a root actor.
 */
function createMissingTargetEffect(actorScope, event, targetId) {
  return {
    kind: 'builtin',
    type: '@xstate.deadLetter',
    exec: execDeadLetterEffect,
    source: actorScope.self,
    target: undefined,
    event,
    reason: 'missingTarget',
    detail: {
      targetId,
      error: new Error(targetId !== undefined ? `Unable to send event to unknown child '${targetId}'` : 'Unable to send event to an undefined actor')
    },
    params: undefined,
    args: []
  };
}

/** @internal Creates a directly executable user effect. */
function createCustomEffect(type, action, params) {
  return {
    kind: 'action',
    exec: action,
    type,
    action: action,
    params,
    args: []
  };
}
function execSpawnEffect(runtime = this.actor.system) {
  return runtime.spawnActor(this.source, this.actor);
}
function execStartEffect(runtime = this.actor.system) {
  // A child stopped before its deferred start (spawned and stopped in the
  // same transition) stays stopped; actors cannot be restarted.
  if (this.actor._processingStatus === 2 /* ProcessingStatus.Stopped */) {
    return;
  }
  return runtime.startActor(this.actor);
}
function execStopEffect(runtime = this.source.system) {
  return runtime.stopActor(this.actor);
}
function execTerminateEffect(runtime = this.actor.system) {
  const termination = this.status === 'done' ? {
    status: 'done',
    output: this.output,
    error: undefined
  } : {
    status: 'error',
    output: undefined,
    error: this.error
  };
  return runtime.terminateActor(this.actor, termination);
}
function execRaiseEffect(runtime = this.source.system) {
  return runtime.scheduleTimer(this.source, {
    ...getTimerKey(this),
    occurrence: this.occurrence
  }, this.delay ?? 0);
}
function execSendToEffect(runtime = this.source.system) {
  assertSendToEvent(this.event);
  if (this.delay !== undefined) {
    return runtime.scheduleTimer(this.source, {
      ...getTimerKey(this),
      occurrence: this.occurrence
    }, this.delay);
  }
  return runtime.sendEvent(this.source, this.target, this.event);
}
function execCancelEffect(runtime = this.source.system) {
  return runtime.cancelTimer(this.source, readTimerKey(this));
}
function updateLogicalTimers(snapshot, effect, actorScope) {
  if (!isBuiltInExecutableEffect(effect)) {
    return snapshot;
  }
  if (effect.type === '@xstate.cancel') {
    const key = readTimerKey(effect);
    if (!snapshot.timers?.some(timer => matchesTimerKey(timer, key))) {
      return snapshot;
    }
    return {
      ...snapshot,
      timers: snapshot.timers.filter(timer => !matchesTimerKey(timer, key))
    };
  }
  if (effect.type !== '@xstate.raise' && effect.type !== '@xstate.sendTo' || effect.delay === undefined) {
    return snapshot;
  }

  // A delayed raise or send without an `id` is numbered by the actor's
  // timer sequence. Built-in timers (`after`, `timeout`) have neither; their
  // event identifies them.
  let nextTimerId = snapshot._nextTimerId ?? 0;
  if (effect.id === undefined && !getBuiltInTimerIdentity(effect.event)) {
    effect.seq = nextTimerId++;
    const args = effect.args;
    args[args.length - 1] = {
      ...args[args.length - 1],
      seq: effect.seq
    };
  }
  const occurrence = snapshot._nextTimerOccurrence ?? 0;
  effect.occurrence = occurrence;
  const target = effect.type === '@xstate.raise' || effect.target === actorScope.self ? 'self' : effect.target;
  const timer = {
    occurrence,
    ...(effect.id !== undefined && {
      id: effect.id
    }),
    ...(effect.seq !== undefined && {
      seq: effect.seq
    }),
    delay: effect.delay,
    type: effect.type,
    event: effect.event,
    target
  };
  // Scheduling a timer that is already pending replaces it in place.
  const key = getTimerKey(timer);
  const timers = snapshot.timers ?? [];
  const index = timers.findIndex(pending => matchesTimerKey(pending, key));
  return {
    ...snapshot,
    timers: index === -1 ? [...timers, timer] : timers.map((pending, i) => i === index ? timer : pending),
    _nextTimerId: nextTimerId,
    _nextTimerOccurrence: occurrence + 1
  };
}
function mergeContextPatch(context, patch) {
  return {
    ...context,
    ...patch
  };
}
function pushBuiltInAction(actions, action, ...args) {
  const actionRecord = {
    action,
    args
  };
  actions.push(actionRecord);
  return actionRecord;
}

/** @internal Max-merges generated-id counter records, copy-on-write. */
function mergeActorIdCounters(current, update) {
  const merged = {
    ...current
  };
  for (const key of Object.keys(update)) {
    merged[key] = Math.max(merged[key] ?? 0, update[key]);
  }
  return merged;
}
function applyChildUpdate(snapshot, update, actorScope) {
  if (update.type === 'add') {
    return {
      ...snapshot,
      children: {
        ...snapshot.children,
        [update.id]: update.actor
      },
      ...(update.counters && {
        _nextActorIds: mergeActorIdCounters(snapshot._nextActorIds, update.counters)
      })
    };
  }
  const children = {
    ...snapshot.children
  };
  let owned = update.actor._parent === actorScope.self;
  for (const key of Object.keys(children)) {
    if (children[key] === update.actor) {
      owned = true;
      delete children[key];
    }
  }
  if (!owned) {
    throw new Error(`Cannot stop child actor ${update.actor.id} of ${actorScope.self.id} because it is not a child` );
  }
  actorScope.system._unregister(update.actor);
  return {
    ...snapshot,
    children
  };
}
function getTransitionActionRecord(action) {
  if (typeof action === 'object' && action !== null && 'action' in action && typeof action.action === 'function') {
    return action;
  }
  return undefined;
}

/** @internal Creates a child and commits its allocation only on success. */
function createChildActorRef(actorScope, logic, options, localAllocation) {
  const allocation = spawnAllocations.get(actorScope) ?? localAllocation;
  try {
    const actor = actorScope.system.createActorRef(logic, options);
    allocation?.actors.push(actor);
    return actor;
  } catch (error) {
    if (options.id !== undefined) allocation?.explicitIds.delete(options.id);
    throw error;
  }
}

/** @internal Discards allocations from an aborted transition. */
function discardSpawnedActors(actorScope) {
  const actors = spawnAllocations.get(actorScope)?.actors.splice(0) ?? [];
  for (const actor of actors) {
    actorScope.system.discardActorRef(actor);
    recordStoppedChild(actorScope, actor);
  }
}

/** @internal Releases tracking refs after successful macrostep calculation. */
function completeSpawnAllocation(actorScope) {
  const allocation = spawnAllocations.get(actorScope);
  if (allocation) allocation.actors.length = 0;
}
function pushSpawnedChild(actions, actor, id, counters) {
  const action = pushBuiltInAction(actions, builtInActions['@xstate.spawn'], actor);
  action.childUpdate = {
    type: 'add',
    actor,
    id,
    counters
  };
}

/**
 * Spawn-allocation state shared by every enqueue object of one transition, so
 * generated ids stay unique and resolvable across action functions and
 * microsteps of the same event.
 */

const spawnAllocations = new WeakMap();
const createSpawnAllocation = () => ({
  actors: [],
  counters: new Map(),
  explicitIds: new Set(),
  stoppedIds: new Set()
});

/**
 * Starts a fresh spawn-allocation transaction for one logical transition.
 * Called at every transition boundary so pure replays from the same snapshot
 * allocate identical ids.
 *
 * @internal
 */
function beginSpawnAllocation(actorScope) {
  spawnAllocations.set(actorScope, createSpawnAllocation());
}

// Read the raw snapshot: getSnapshot() throws while the actor initializes,
// and entry actions run before any snapshot exists.
function getWorkingSnapshotOf(actorScope) {
  return actorScope.self._snapshot;
}
function resolveTransitionSpawnSource(registeredActors, source) {
  if (typeof source === 'string') {
    const logic = registeredActors?.[source];
    if (!logic) {
      throw new Error(`Actor source '${source}' is not provided` );
    }
    return {
      logic,
      src: source
    };
  }
  if (!registeredActors) {
    return {
      logic: source,
      src: undefined
    };
  }
  return {
    logic: source,
    src: resolveRegisteredActorSource(registeredActors, source)
  };
}

/**
 * Internal helper actors (listeners, subscriptions) number their ids from
 * system-level counters under `@xstate.`-prefixed names; snapshot-owned
 * children number from per-snapshot counters. The two spaces only stay
 * collision-free because their prefixes are disjoint, so user sources must
 * not enter the reserved `xstate.` / `@xstate.` namespaces.
 */
function assertUnreservedPrefix(prefix) {
  if ((prefix.startsWith('xstate.') || prefix.startsWith('@xstate.'))) {
    throw new Error(`Child actor ids with the "xstate." or "@xstate." prefix are reserved for internal actors; rename the "${prefix}" source or logic id.`);
  }
}

/**
 * The next free index for a prefix. The parent snapshot's persisted counter
 * is always a floor, so a freed id is never handed out again — not even when
 * an explicit id reserved a lower one earlier in the transition.
 */
function nextChildIndex(actorScope, allocation, prefix) {
  return Math.max(allocation.counters.get(prefix) ?? 0, getWorkingSnapshotOf(actorScope)?._nextActorIds?.[prefix] ?? 0);
}

/**
 * The next generated index for a prefix that is not claimed in this
 * transition or held by a live child, such as an implicit invoke id
 * (`worker:0` for an invoke in state `worker`). Does not allocate.
 */
function nextFreeChildIndex(actorScope, allocation, prefix) {
  let next = nextChildIndex(actorScope, allocation, prefix);
  const children = getWorkingSnapshotOf(actorScope)?.children;
  while (allocation.explicitIds.has(`${prefix}:${next}`) || children?.[`${prefix}:${next}`]) {
    next++;
  }
  return next;
}

/**
 * Allocates the next generated child id for the transition's allocation
 * transaction, seeded from the parent snapshot's own persisted counters. This
 * is the single allocator for snapshot-owned children (`enq.spawn` and
 * context-factory spawns); a correct allocation cannot collide.
 *
 * @internal
 */
function allocateChildId(actorScope, src, localAllocation) {
  if (!spawnAllocations.get(actorScope)) {
    console.warn('A child id was generated outside a spawn-allocation transaction; ids may repeat across enqueue objects. Transition entry points must call beginSpawnAllocation().');
  }
  const allocation = spawnAllocations.get(actorScope) ?? localAllocation ?? createSpawnAllocation();
  const prefix = getActorIdPrefix(src);
  assertUnreservedPrefix(prefix);
  const next = nextFreeChildIndex(actorScope, allocation, prefix);
  allocation.counters.set(prefix, next + 1);
  return {
    id: `${prefix}:${next}`,
    counters: {
      [prefix]: next + 1
    }
  };
}

/**
 * Requires an explicit child id to be unoccupied before a spawn or invoke
 * claims it: an address must name at most one live actor. An id is occupied
 * when a child of this parent already holds it and this transition has not
 * stopped that child, or when an earlier spawn of this transition claimed it.
 *
 * @internal
 */
function assertChildIdFree(actorScope, id, localAllocation) {
  const allocation = spawnAllocations.get(actorScope) ?? localAllocation ?? createSpawnAllocation();
  const existing = getWorkingSnapshotOf(actorScope)?.children?.[id];
  // A terminated child no longer occupies its id: it relayed its completion
  // and is removed from `children` right after the transition handling it,
  // so the supervisor pattern — respawn under the same name while handling
  // the child's done/error event — must not conflict with the outgoing
  // entry. Remote handles never expose a terminal status locally; the
  // completion event that removes one is the owning runtime's business.
  const occupied = existing !== undefined && !allocation.stoppedIds.has(id) && existing.getSnapshot().status === 'active';
  if (allocation.explicitIds.has(id) || occupied) {
    throw new Error(`Cannot spawn child actor with id '${id}': the id is already in use by another child of '${actorScope.self.id}'. Stop the existing child before reusing its id.` );
  }
  allocation.explicitIds.add(id);
}

/**
 * Records that this transition stopped a child, freeing its id for a later
 * spawn or invoke of the same transition (the invoke restart pattern).
 *
 * @internal
 */
function recordStoppedChild(actorScope, actor) {
  const allocation = spawnAllocations.get(actorScope);
  if (allocation) {
    allocation.stoppedIds.add(actor.id);
    allocation.explicitIds.delete(actor.id);
  }
}

/**
 * Reserves an explicit generated-shaped id (`worker:5`) in the transaction
 * and the parent snapshot, so live runs and pure replays allocate the same
 * later ids even after this child is removed.
 *
 * @internal
 */
function reserveChildId(actorScope, id, localAllocation) {
  const generated = parseGeneratedActorId(id);
  if (!generated) {
    return undefined;
  }
  assertUnreservedPrefix(generated.prefix);
  const allocation = spawnAllocations.get(actorScope) ?? localAllocation ?? createSpawnAllocation();
  // The requested id is used as asked, but numbering continues from the
  // highest reservation: an explicit low id never rewinds the counter.
  const next = Math.max(nextChildIndex(actorScope, allocation, generated.prefix), generated.index + 1);
  allocation.counters.set(generated.prefix, next);
  return {
    [generated.prefix]: next
  };
}

/**
 * The counters allocated so far in the transition's transaction, for
 * committing into a snapshot built outside `applyChildUpdate` (the
 * pre-initial snapshot with context-factory spawns).
 *
 * @internal
 */
function takeSpawnAllocationCounters(actorScope) {
  const counters = spawnAllocations.get(actorScope)?.counters;
  if (!counters?.size) {
    return undefined;
  }
  return Object.fromEntries(counters);
}

/**
 * Scopes whose `self` is not the evaluated snapshot's actor (the shared
 * `snapshot.can(...)` scope), so spawned inert refs have no address.
 *
 * @internal
 */
const detachedScopes = new WeakSet();
function assertRaiseEvent(event) {
  if (typeof event === 'string') {
    throw new Error(`Only event objects may be used with raise; use raise({ type: "${event}" }) instead` );
  }
}
function createTransitionEnqueue(actorScope, actions, internalEvents, {
  registeredActors,
  actorSubscriptions = false,
  createActors = true,
  onRefProducingCall
} = {}) {
  // Paths that never begin a transaction keep a per-enqueue scope.
  const localAllocation = spawnAllocations.get(actorScope) ?? createSpawnAllocation();
  const props = {
    cancel: id => {
      pushBuiltInAction(actions, builtInActions['@xstate.cancel'], actorScope, typeof id === 'string' ? {
        id
      } : id);
    },
    emit: emittedEvent => {
      actions.push(emittedEvent);
    },
    log: (...args) => {
      pushBuiltInAction(actions, actorScope.logger, ...args);
    },
    raise: (raisedEvent, options) => {
      assertRaiseEvent(raisedEvent);
      if (options?.delay !== undefined) {
        pushBuiltInAction(actions, builtInActions['@xstate.raise'], actorScope, raisedEvent, options);
      } else {
        internalEvents.push(raisedEvent);
      }
    },
    spawn: (source, options) => {
      const {
        logic,
        src
      } = resolveTransitionSpawnSource(registeredActors, source);
      if (!createActors) {
        onRefProducingCall?.();
        // Speculative evaluation creates no actor and allocates no id: return
        // an inert ref with the id this spawn would get.
        const prefix = getActorIdPrefix(src ?? logic);
        const id = options?.id ?? `${prefix}:${nextFreeChildIndex(actorScope, spawnAllocations.get(actorScope) ?? localAllocation, prefix)}`;
        return createInertActorRef({
          id,
          address: detachedScopes.has(actorScope) ? undefined : `${actorScope.self.address}/${encodeAddressSegment(id)}`,
          src
        });
      }
      // Generated ids allocate from the parent snapshot's own counters
      // through the transition's allocation transaction; explicit
      // generated-shaped ids reserve their numbering the same way.
      let id = options?.id;
      let counters;
      if (id === undefined) {
        ({
          id,
          counters
        } = allocateChildId(actorScope, src ?? logic, localAllocation));
      } else {
        assertChildIdFree(actorScope, id, localAllocation);
        counters = reserveChildId(actorScope, id, localAllocation);
      }
      const actor = createChildActorRef(actorScope, logic, {
        ...options,
        ...(src !== undefined && {
          src
        }),
        id,
        parent: actorScope.self
      }, localAllocation);
      pushSpawnedChild(actions, actor, id, counters);
      return actor;
    },
    sendTo: (actor, event, options) => {
      // A missing target (undefined ref, unknown child id, or `parent` of a
      // root actor) resolves to a dead letter in `resolveActionsWithContext`.
      pushBuiltInAction(actions, builtInActions['@xstate.sendTo'], actorScope, actor, event, options);
    },
    stop: actor => {
      if (actor) {
        // enq.stop accepts the consumer ActorRef contract; refs handed to
        // machine code are always full actor instances at runtime.
        const actorInstance = actor;
        const action = pushBuiltInAction(actions, builtInActions['@xstate.stop'], actorScope, actorInstance);
        action.childUpdate = {
          type: 'remove',
          actor: actorInstance
        };
        recordStoppedChild(actorScope, actorInstance);
      }
    }
  };
  if (actorSubscriptions) {
    Object.assign(props, {
      listen: (actor, eventType, mapper) => {
        if (!createActors) {
          onRefProducingCall?.();
          return {
            id: undefined
          };
        }
        const input = {
          actor,
          eventType,
          mapper
        };
        const listenerActor = createChildActorRef(actorScope, listenerLogic, {
          input,
          parent: actorScope.self
        });
        pushBuiltInAction(actions, builtInActions['@xstate.spawn'], listenerActor);
        return listenerActor;
      },
      subscribeTo: (actor, mappers) => {
        if (!createActors) {
          onRefProducingCall?.();
          return {
            id: undefined
          };
        }
        const normalizedMappers = typeof mappers === 'function' ? {
          snapshot: mappers
        } : mappers;
        const input = {
          actor,
          mappers: normalizedMappers
        };
        const subscriptionActor = createChildActorRef(actorScope, subscriptionLogic, {
          input,
          parent: actorScope.self
        });
        pushBuiltInAction(actions, builtInActions['@xstate.spawn'], subscriptionActor);
        return subscriptionActor;
      }
    });
  }

  // The handle is only valid while its function runs; `closeTransitionEnqueue`
  // invalidates it once the function returns.
  let closed = false;
  const guard = fn => (...args) => closed ? lateEnqueueCall() : fn(...args);
  for (const key of Object.keys(props)) {
    props[key] = guard(props[key]);
  }
  const enqueue = createEnqueueObject(props, guard((action, ...args) => {
    // A named action is `undefined` when it has no implementation. Skip it:
    // an `{ action, args }` record without a function would be emitted as
    // an event. Speculative passes (`can()`, conflict resolution) run with
    // `createActors: false`; warn only when the transition really runs.
    if (typeof action !== 'function') {
      if (createActors) {
        warnNotAFunction(action);
      }
      return;
    }
    pushBuiltInAction(actions, action, ...args);
  }));
  enqueueClosers.set(enqueue, () => {
    closed = true;
  });
  return enqueue;
}
const enqueueClosers = new WeakMap();

/**
 * @internal Invalidates an enqueue handle after the function it was passed
 * to returned. Later `enq.*` calls throw in development and no-op in
 * production.
 */
function closeTransitionEnqueue(enqueue) {
  enqueueClosers.get(enqueue)?.();
}

/** @internal Handles an `enq.*` call made after its function returned. */
function lateEnqueueCall() {
  {
    throw new Error('enq.* called after the transition function returned');
  }
}
function warnNotAFunction(value) {
  const received = typeof value === 'string' ? `the string "${value}"` : value !== null && typeof value === 'object' ? 'an object' : String(value);
  console.warn(`enq(...) received ${received} instead of a function, so nothing was enqueued. A named action is undefined when it has no implementation: implement it in setup({ actions }) or the machine config, or pass it to machine.provide({ actions }).`);
}
function getBuiltInActionFields(action, args) {
  switch (action) {
    case builtInActions['@xstate.spawn']:
      {
        const [actor] = args;
        return {
          type: '@xstate.spawn',
          kind: 'builtin',
          exec: execSpawnEffect,
          source: actor._parent,
          actor,
          id: actor.id,
          logic: actor.logic,
          src: actor.src,
          input: actor.options?.input
        };
      }
    case builtInActions['@xstate.raise']:
      {
        const [, event, options] = args;
        return {
          type: '@xstate.raise',
          kind: 'builtin',
          exec: execRaiseEffect,
          source: args[0].self,
          event,
          id: options?.id,
          delay: options?.delay
        };
      }
    case builtInActions['@xstate.sendTo']:
      {
        const [, target, event, options] = args;
        return {
          type: '@xstate.sendTo',
          kind: 'builtin',
          exec: execSendToEffect,
          source: args[0].self,
          target,
          event,
          id: options?.id,
          delay: options?.delay
        };
      }
    case builtInActions['@xstate.cancel']:
      {
        const [, key] = args;
        return {
          type: '@xstate.cancel',
          kind: 'builtin',
          exec: execCancelEffect,
          source: args[0].self,
          ...key
        };
      }
    case builtInActions['@xstate.stop']:
      {
        const [, actor] = args;
        return {
          type: '@xstate.stop',
          kind: 'builtin',
          exec: execStopEffect,
          source: args[0].self,
          actor,
          id: actor.id
        };
      }
    default:
      return undefined;
  }
}

/** @internal Creates an actor-start effect, including for restored children. */
function createStartEffect(actor) {
  const args = [actor];
  return {
    kind: 'builtin',
    exec: execStartEffect,
    type: XSTATE_START,
    source: actor._parent,
    params: undefined,
    args,
    actor,
    id: actor.id
  };
}

/** @internal Recreates a pending logical timer without re-entering its state. */
function createTimerEffect(actorScope, timer, delay) {
  const source = actorScope.self;
  const options = {
    id: timer.id,
    seq: timer.seq,
    delay
  };
  if (timer.type === '@xstate.raise') {
    return {
      kind: 'builtin',
      type: timer.type,
      source,
      event: timer.event,
      id: timer.id,
      occurrence: timer.occurrence,
      ...(timer.seq !== undefined && {
        seq: timer.seq
      }),
      delay,
      params: undefined,
      args: [actorScope, timer.event, options],
      exec: execRaiseEffect
    };
  }
  const target = timer.target === 'self' ? source : timer.target;
  return {
    kind: 'builtin',
    type: timer.type,
    source,
    target,
    event: timer.event,
    id: timer.id,
    occurrence: timer.occurrence,
    ...(timer.seq !== undefined && {
      seq: timer.seq
    }),
    delay,
    params: undefined,
    args: [actorScope, target, timer.event, options],
    exec: execSendToEffect
  };
}
function createSpawnEffect(actor) {
  const args = [actor];
  return {
    kind: 'builtin',
    exec: execSpawnEffect,
    type: XSTATE_SPAWN,
    source: actor._parent,
    params: undefined,
    args,
    actor,
    id: actor.id,
    logic: actor.logic,
    src: actor.src,
    input: actor.options?.input
  };
}

/** @internal Creates an immediate actor-to-actor delivery effect. */
function createSendToEffect(actorScope, target, event) {
  const args = [actorScope, target, event, {}];
  return {
    kind: 'builtin',
    exec: execSendToEffect,
    type: '@xstate.sendTo',
    source: actorScope.self,
    target,
    event,
    id: undefined,
    delay: undefined,
    params: undefined,
    args
  };
}

/** @internal Creates the terminal lifecycle effect for an actor. */
function createTerminationEffect(actorScope, snapshot) {
  if (snapshot.status !== 'done' && snapshot.status !== 'error') {
    throw new Error('Cannot terminate an active or stopped actor' );
  }
  const termination = snapshot.status === 'done' ? {
    status: 'done',
    output: snapshot.output,
    error: undefined
  } : {
    status: 'error',
    output: undefined,
    error: snapshot.error
  };
  const args = [actorScope.self, termination];
  return {
    kind: 'builtin',
    exec: execTerminateEffect,
    type: XSTATE_TERMINATE,
    source: actorScope.self,
    actor: actorScope.self,
    id: actorScope.self.id,
    ...termination,
    params: undefined,
    args
  };
}

/**
 * Ensures that a newly terminal snapshot has exactly one ordered actor
 * termination effect.
 *
 * @internal
 */
function finalizeTransitionResult(actorScope, previousSnapshot, [nextSnapshot, effects]) {
  const becameTerminal = nextSnapshot.status === 'done' || nextSnapshot.status === 'error';
  const wasTerminal = previousSnapshot?.status === 'done' || previousSnapshot?.status === 'error';
  const hasTerminationEffect = effects.some(effect => typeof effect === 'object' && effect !== null && 'type' in effect && effect.type === XSTATE_TERMINATE);
  return becameTerminal && !wasTerminal && !hasTerminationEffect ? [nextSnapshot, [...effects, createTerminationEffect(actorScope, nextSnapshot)]] : [nextSnapshot, effects];
}

/**
 * Attached (listener/subscription) starts are ordered before child starts so
 * that a listener/subscription captures events emitted synchronously as its
 * target actor starts.
 */
function deriveDeferredStarts(effects) {
  const attachedStarts = [];
  const childStarts = [];
  for (const effect of effects) {
    if (!isBuiltInExecutableEffect(effect) || effect.type !== XSTATE_SPAWN) {
      continue;
    }
    const {
      actor,
      logic
    } = effect;
    const start = createStartEffect(actor);
    if (logic === listenerLogic || logic === subscriptionLogic) {
      attachedStarts.push(start);
    } else {
      childStarts.push(start);
    }
  }
  return [...attachedStarts, ...childStarts];
}

/** @public */
function isBuiltInExecutableEffect(action) {
  return action.kind === 'builtin';
}

/**
 * Executes transition effects sequentially, awaiting each runtime operation.
 *
 * @public
 */
async function executeEffects(effects, runtime) {
  for (const effect of effects) {
    await effect.exec(runtime);
  }
}
function resolveActionsWithContext(currentSnapshot, _event, actorScope, actions) {
  let intermediateSnapshot = currentSnapshot;
  const executableActions = [];
  for (const action of actions) {
    const isInline = typeof action === 'function';
    const actionRecord = getTransitionActionRecord(action);
    let resolvedActionArgs = actionRecord?.args;
    if (actionRecord?.action === builtInActions['@xstate.sendTo'] && (actionRecord.args[1] === undefined || typeof actionRecord.args[1] === 'string')) {
      const childId = actionRecord.args[1];
      const target = childId !== undefined && Object.hasOwn(intermediateSnapshot.children, childId) ? intermediateSnapshot.children[childId] : undefined;
      if (!target) {
        // Boundary fault: the event is dead-lettered and the sender keeps
        // running; a missing target is never an actor error.
        executableActions.push(createMissingTargetEffect(actorScope, actionRecord.args[2], childId));
        continue;
      }
      resolvedActionArgs = [actionRecord.args[0], target, ...actionRecord.args.slice(2)];
    }
    // A ref that went through JSON stays address-backed through effects and
    // timers: delivery resolves it to whichever actor is live at the address
    // then, routes it through a host runtime, or reports a dead letter.

    const resolvedAction = isInline ? action : actionRecord ? actionRecord.action.bind(null, ...resolvedActionArgs) : false;
    let actionParams = undefined;
    if (typeof action === 'object' && action !== null) {
      const {
        type: _,
        childUpdate: _childUpdate,
        ...emittedEventParams
      } = action;
      actionParams = emittedEventParams;
    }
    if (actionRecord?.childUpdate) {
      intermediateSnapshot = applyChildUpdate(intermediateSnapshot, actionRecord.childUpdate, actorScope);
    }
    if (!resolvedAction || !('resolve' in resolvedAction)) {
      const builtInFields = typeof action === 'object' && action !== null && 'action' in action && typeof action.action === 'function' ? getBuiltInActionFields(action.action, resolvedActionArgs) : undefined;
      const isEmittedEvent = typeof action === 'object' && action !== null && !actionRecord;
      const executableAction = {
        kind: builtInFields ? 'builtin' : isEmittedEvent ? 'emit' : 'action',
        type: typeof action === 'object' ? 'action' in action && typeof action.action === 'function' ? action.action.name ?? '(anonymous)' : action.type : action.name || '(anonymous)',
        params: builtInFields ? undefined : actionParams,
        args: typeof action === 'object' && 'action' in action ? resolvedActionArgs : [],
        ...(builtInFields ? {} : isEmittedEvent ? {
          source: actorScope.self,
          event: action
        } : {
          action: actionRecord?.action ?? (isInline ? action : undefined)
        }),
        ...(!builtInFields ? {
          exec: isEmittedEvent ? execEmitEffect : execCustomEffect
        } : {}),
        ...builtInFields
      };
      const typedExecutableEffect = executableAction;
      intermediateSnapshot = updateLogicalTimers(intermediateSnapshot, typedExecutableEffect, actorScope);
      executableActions.push(typedExecutableEffect);
      continue;
    }
  }
  return [intermediateSnapshot, executableActions];
}
function createEnqueueObject(props, action) {
  const enqueueFn = (fn, ...args) => {
    action(fn, ...args);
  };
  Object.assign(enqueueFn, {
    cancel: noop,
    emit: noop,
    log: noop,
    raise: noop,
    spawn: emptyActor,
    sendTo: noop,
    stop: noop,
    listen: emptyActor,
    subscribeTo: emptyActor,
    ...props
  });
  return enqueueFn;
}
const noop = () => {};
const emptyActor = () => ({});

const shorthandUnits = new Map([['h', 3600000], ['m', 60000], ['s', 1000], ['ms', 1]]);
function parseShorthandDuration(duration) {
  const segment = /([0-9]+(?:\.[0-9]+)?|\.[0-9]+)(ms|h|m|s)/y;
  let previousUnit = Infinity;
  let milliseconds = 0;
  while (segment.lastIndex < duration.length) {
    const match = segment.exec(duration);
    if (!match) {
      return undefined;
    }
    const [, amount, unit] = match;
    const multiplier = shorthandUnits.get(unit);
    if (multiplier === undefined || multiplier >= previousUnit || amount.includes('.') && segment.lastIndex < duration.length) {
      return undefined;
    }
    milliseconds += Number(amount) * multiplier;
    previousUnit = multiplier;
  }
  return previousUnit !== Infinity && Number.isFinite(milliseconds) ? milliseconds : undefined;
}
function parseDurationToMilliseconds(duration, allowShorthand = true) {
  const normalizedDuration = duration.trim();
  const millisecondsMatch = normalizedDuration.match(/^(\d+)ms$/i);
  if (millisecondsMatch) {
    const milliseconds = parseInt(millisecondsMatch[1], 10);
    return Number.isFinite(milliseconds) ? milliseconds : undefined;
  }
  const secondsMatch = normalizedDuration.match(/^(\d*)(\.?)(\d*)s$/i);
  if (secondsMatch && (secondsMatch[1] || secondsMatch[3])) {
    const wholePart = secondsMatch[1] ? parseInt(secondsMatch[1], 10) : 0;
    const hasDecimal = !!secondsMatch[2];
    const fracPart = secondsMatch[3] ? parseInt(secondsMatch[3].padEnd(3, '0').slice(0, 3), 10) : 0;
    const milliseconds = wholePart * 1000 + (hasDecimal ? fracPart : 0);
    return Number.isFinite(milliseconds) ? milliseconds : undefined;
  }
  const iso8601DurationMatch = normalizedDuration.match(/^P(?:(?<weeks>\d+(?:[.,]\d+)?)W)?(?:(?<days>\d+(?:[.,]\d+)?)D)?(?:T(?:(?<hours>\d+(?:[.,]\d+)?)H)?(?:(?<minutes>\d+(?:[.,]\d+)?)M)?(?:(?<seconds>\d+(?:[.,]\d+)?)S)?)?$/i);
  if (!iso8601DurationMatch?.groups) {
    return allowShorthand ? parseShorthandDuration(duration) : undefined;
  }
  const {
    weeks,
    days,
    hours,
    minutes,
    seconds
  } = iso8601DurationMatch.groups;
  if (!weeks && !days && !hours && !minutes && !seconds) {
    return undefined;
  }
  const toNumber = value => value ? Number(value.replace(',', '.')) : 0;
  return toNumber(weeks) * 7 * 24 * 60 * 60 * 1000 + toNumber(days) * 24 * 60 * 60 * 1000 + toNumber(hours) * 60 * 60 * 1000 + toNumber(minutes) * 60 * 1000 + toNumber(seconds) * 1000;
}

/**
 * Converts a delay (milliseconds, shorthand or an ISO 8601 duration) to
 * milliseconds. Exported for `@xstate/scxml`; not part of the stable API.
 *
 * @experimental
 */
function parseDelayToMilliseconds(delay, allowShorthand = true) {
  if (delay === undefined) {
    return undefined;
  }
  if (typeof delay === 'number') {
    return delay;
  }
  return parseDurationToMilliseconds(delay, allowShorthand);
}

/** Marks the internal lazy scope without imposing structure on custom runtimes. @internal */
const lazyActorScope = Symbol();
/** Whether actor capabilities are represented by a lazy pure-transition scope. @internal */
function isLazyActorScope(actorScope) {
  return !!actorScope[lazyActorScope];
}

/** Reads parent metadata without otherwise touching actor capabilities. @internal */
function getActorScopeParent(actorScope) {
  return isLazyActorScope(actorScope) ? actorScope._parent : actorScope.self._parent;
}

/** Adds only `self`, preserving callback surfaces that expose no other capabilities. @internal */
function withActorSelf(args, actorScope) {
  if (!isLazyActorScope(actorScope)) {
    return Object.assign(args, {
      self: actorScope.self
    });
  }
  Object.defineProperty(args, 'self', {
    enumerable: true,
    get: () => actorScope.self
  });
  return args;
}

/** Adds the actor reference and parent without exposing the system. @internal */
function withActorSelfAndParent(args, actorScope) {
  if (!isLazyActorScope(actorScope)) {
    const self = actorScope.self;
    return Object.assign(args, {
      self,
      parent: self._parent
    });
  }
  Object.defineProperties(args, {
    self: {
      enumerable: true,
      get: () => actorScope.self
    },
    parent: {
      enumerable: true,
      get: () => getActorScopeParent(actorScope)
    }
  });
  return args;
}

/** Adds actor capabilities without reading them until the callback does. @internal */
function withActorScope(args, actorScope) {
  if (!isLazyActorScope(actorScope)) {
    const actorArgs = args;
    const self = actorScope.self;
    actorArgs.self = self;
    actorArgs.system = actorScope.system;
    actorArgs.parent = self._parent;
    return actorArgs;
  }
  Object.defineProperties(args, {
    self: {
      enumerable: true,
      get: () => actorScope.self
    },
    system: {
      enumerable: true,
      get: () => actorScope.system
    },
    parent: {
      enumerable: true,
      get: () => getActorScopeParent(actorScope)
    }
  });
  return args;
}

/** @internal */
function setInertActorScopeSnapshot(actorScope, snapshot, attachActorRef = true) {
  const lazyState = getLazyInertActorState(actorScope);
  if (lazyState) {
    lazyState.snapshot = snapshot;
    const scope = lazyState.materialized ?? lazyState.identityScope;
    if (scope) {
      scope.self._snapshot = snapshot;
    }
  } else {
    actorScope.self._snapshot = snapshot;
  }
  if (attachActorRef && snapshot && typeof snapshot === 'object') {
    setSnapshotActorRef(snapshot, actorScope.self);
  }
  return snapshot;
}

/** @internal */
function isInertActorScope(actorScope) {
  return !!getLazyInertActorState(actorScope) || !!actorScope.self.options?._inert;
}

/** @internal */
function attachSnapshotActorRef(actorScope, snapshot) {
  setInertActorScopeSnapshot(actorScope, snapshot, false);
  const lazyState = getLazyInertActorState(actorScope);
  snapshotActorScopes.set(snapshot, actorScope);
  const create = () => {
    setSnapshotActorRef(snapshot, actorScope.self, actorScope.system);
    return getSnapshotActorRef(snapshot);
  };
  if (lazyState) {
    if (lazyState.materialized) {
      lazyState.identityProvider = create;
    } else {
      lazyState.identityProvider ??= create;
    }
  }
  setLazySnapshotActorRef(snapshot, create);
  return snapshot;
}
/** Records the materialized scope and releases its consumed source. */
function commitMaterialization(state, scope) {
  // Dropping the consumed source keeps this scope from retaining earlier snapshots.
  state.sourceRef = undefined;
  state.sourceChildren = {};
  state.materialized = scope;
  state.materialize = () => scope;
  return scope;
}
const lazyInertActorState = Symbol();
const snapshotActorScopes = new WeakMap();
let inertActorMaterializationObserver;
function getLazyInertActorState(actorScope) {
  return actorScope[lazyInertActorState];
}
function materializeInertActorScope(actorScope) {
  return getLazyInertActorState(actorScope).materialize();
}
const lazyInertActorScopePrototype = {
  [lazyActorScope]: true,
  get _parent() {
    const actorScope = this;
    const state = getLazyInertActorState(actorScope);
    return state.parentKnown ? state.parent : materializeInertActorScope(actorScope).self._parent;
  },
  get self() {
    return materializeInertActorScope(this).self;
  },
  get defer() {
    return materializeInertActorScope(this).defer;
  },
  get id() {
    return materializeInertActorScope(this).id;
  },
  get logger() {
    return materializeInertActorScope(this).logger;
  },
  get sessionId() {
    return materializeInertActorScope(this).sessionId;
  },
  get stopChild() {
    return materializeInertActorScope(this).stopChild;
  },
  get system() {
    return materializeInertActorScope(this).system;
  },
  get emit() {
    return materializeInertActorScope(this).emit;
  },
  get actionExecutor() {
    return materializeInertActorScope(this).actionExecutor;
  }
};

/** Creates a transactional planning scope backed by an inert actor. */
function createMaterializedInertActorScope(actorLogic, sourceRef, sourceChildren, currentSnapshot, sourceSelf, owner) {
  inertActorMaterializationObserver?.();
  const snapshotRef = sourceRef?.(currentSnapshot);
  const previousSelf = sourceSelf ?? snapshotRef?.actor;
  const baseSystem = previousSelf?.system;
  const system = previousSelf && baseSystem ? createSnapshotSystem(baseSystem, sourceChildren, sourceSelf ? undefined : snapshotRef?.systemState, owner) : undefined;
  const self = createActor(actorLogic, {
    _inert: true,
    ...(previousSelf ? {
      id: previousSelf.id,
      _sessionId: previousSelf.sessionId
    } : {}),
    ...(system ? {
      _systemRef: {
        current: system
      }
    } : {})
  });
  if (previousSelf?._parent) {
    self._parent = previousSelf._parent;
    // `address` memoizes on first read assuming `_parent` is final; nothing
    // reads it between construction and this assignment, but drop any memo so
    // a future construction-time read cannot pin a root-shaped address.
    self._address = undefined;
  }
  // Reuse the branch actor's scope while keeping planning transactional.
  const scope = Object.create(self._actorScope, {
    defer: {
      value: () => {}
    },
    stopChild: {
      value: child => child._stop()
    },
    actionExecutor: {
      value: () => {}
    },
    _snapshot: {
      enumerable: true,
      configurable: true,
      get: () => self._snapshot,
      set: snapshot => {
        self._snapshot = snapshot;
      }
    }
  });
  if (currentSnapshot) {
    scope._snapshot = currentSnapshot;
  }
  return scope;
}
function createIdentityScope(actorLogic, sourceSelf, owner) {
  const identitySnapshot = {};
  let identityRef;
  const cell = {};
  const setSnapshot = snapshot => {
    cell.snapshot = snapshot && typeof snapshot === 'object' ? new WeakRef(snapshot) : undefined;
  };
  const getIdentityScope = () => {
    if (!cell.scope) {
      cell.scope = createMaterializedInertActorScope(actorLogic, undefined, {}, undefined, sourceSelf, owner);
      const actor = Object.getPrototypeOf(cell.scope).self;
      Object.defineProperty(actor, '_snapshot', {
        configurable: true,
        enumerable: true,
        ...(isAmbientInspectionActive() ? {
          writable: true,
          value: cell.snapshot?.deref()
        } : {
          get: () => cell.snapshot?.deref(),
          set: setSnapshot
        })
      });
    }
    return cell.scope;
  };
  return {
    setSnapshot,
    getScope: getIdentityScope,
    peekScope: () => cell.scope,
    getRef: snapshot => {
      if (!cell.snapshot?.deref() && snapshot !== undefined) {
        setSnapshot(snapshot);
      }
      if (identityRef) {
        return identityRef;
      }
      const scope = getIdentityScope();
      setSnapshotActorRef(identitySnapshot, scope.self, scope.system);
      return identityRef = getSnapshotActorRef(identitySnapshot);
    }
  };
}

/** @internal */
function createInertActorScope(actorLogic, snapshot, sourceSelf, sourceActorScope) {
  const sourceScope = sourceActorScope ?? (snapshot && typeof snapshot === 'object' ? snapshotActorScopes.get(snapshot) : undefined);
  const sourceState = sourceScope ? getLazyInertActorState(sourceScope) : undefined;
  const eagerSourceRef = snapshot && typeof snapshot === 'object' ? peekSnapshotActorRef(snapshot) : undefined;
  const sourceRef = sourceState?.identityProvider ?? (snapshot && typeof snapshot === 'object' ? getSnapshotActorRefProvider(snapshot) : undefined);
  const state = {
    snapshot,
    sourceRef,
    sourceChildren: isMachineSnapshot(snapshot) ? snapshot.children : {},
    identityProvider: sourceState?.identityProvider ?? sourceRef,
    parent: sourceSelf?._parent ?? sourceState?.parent ?? eagerSourceRef?.actor._parent,
    // Only the outermost scope of an owned transition belongs to the owner;
    // scopes for its intermediate snapshots inherit it, and nested pure
    // transitions run unowned.
    owner: sourceActorScope ? sourceState?.owner : takeExecutionOwner(),
    parentKnown: !!sourceSelf || !!sourceState?.parentKnown || !!eagerSourceRef || !snapshot
  };
  state.materialize = () => {
    const scope = createMaterializedInertActorScope(actorLogic, state.sourceRef, state.sourceChildren, state.snapshot, sourceSelf, state.owner);
    return commitMaterialization(state, scope);
  };
  if (!state.identityProvider && !snapshot) {
    const identity = createIdentityScope(actorLogic, sourceSelf, state.owner);
    let currentSnapshot;
    Object.defineProperty(state, 'snapshot', {
      configurable: true,
      get: () => currentSnapshot,
      set: snapshot => {
        currentSnapshot = snapshot;
        identity.setSnapshot(snapshot);
      }
    });
    Object.defineProperty(state, 'identityScope', {
      configurable: true,
      get: () => identity.peekScope()
    });
    state.materialize = () => {
      const scope = identity.getScope();
      Object.defineProperty(Object.getPrototypeOf(scope).self, '_snapshot', {
        configurable: true,
        enumerable: true,
        writable: true,
        value: state.snapshot
      });
      return commitMaterialization(state, scope);
    };
    state.identityProvider = identity.getRef;
  }
  const actorScope = Object.create(lazyInertActorScopePrototype);
  actorScope[lazyInertActorState] = state;
  return actorScope;
}

function getConfiguredDelayValue(delay, delaySource) {
  if (typeof delay !== 'string') {
    return delay;
  }
  const referencedDelay = delaySource[delay];
  if (referencedDelay !== undefined) {
    return referencedDelay;
  }
  const parsedDelay = parseDurationToMilliseconds(delay);
  if (parsedDelay === undefined) {
    throw new Error(`Invalid delay "${delay}": not a configured delay name or a valid duration string (e.g. "500ms", "1.5s", "PT1M30S").` );
  }
  return parsedDelay;
}
function resolveDelay(delay, delaySource, args) {
  if (typeof delay === 'function') {
    return delay(args);
  }
  const configuredDelay = getConfiguredDelayValue(delay, delaySource);
  if (typeof configuredDelay === 'function') {
    return configuredDelay(args);
  }
  return configuredDelay;
}
function getStateInput(snapshot, stateNodeId) {
  return snapshot._stateInputs?.[stateNodeId];
}
function isAtomicStateNode(stateNode) {
  return stateNode.type === 'atomic' || stateNode.type === 'final' || stateNode.type === 'choice';
}
function getChildren(stateNode) {
  return Object.values(stateNode.states).filter(sn => sn.type !== 'history');
}
function getProperAncestors(stateNode, toStateNode) {
  const ancestors = [];
  if (toStateNode === stateNode) {
    return ancestors;
  }

  // add all ancestors
  let m = stateNode.parent;
  while (m && m !== toStateNode) {
    ancestors.push(m);
    m = m.parent;
  }
  return ancestors;
}
function getAllStateNodes(stateNodes) {
  const nodeSet = new Set(stateNodes);
  const activeParentSet = new Set();
  for (const stateNode of nodeSet) {
    if (stateNode.parent) {
      activeParentSet.add(stateNode.parent);
    }
  }

  // add descendants
  for (const s of nodeSet) {
    // if previously active, add existing child nodes
    if (s.type === 'compound' && !activeParentSet.has(s)) {
      for (const sn of getInitialStateNodes(s)) {
        nodeSet.add(sn);
      }
      continue;
    }
    if (s.type === 'parallel') {
      for (const child of getChildren(s)) {
        if (!nodeSet.has(child)) {
          const initialStates = getInitialStateNodes(child);
          for (const initialStateNode of initialStates) {
            nodeSet.add(initialStateNode);
          }
        }
      }
    }
  }

  // add all ancestors
  // Stop walking up as soon as we hit a node already in the set: its own
  // ancestor chain is guaranteed to be added when it is visited by this loop
  // (Set iteration visits elements added during iteration), so shared ancestor
  // chains are never re-walked once per descendant.
  for (const s of nodeSet) {
    let m = s.parent;
    while (m && !nodeSet.has(m)) {
      nodeSet.add(m);
      m = m.parent;
    }
  }
  return nodeSet;
}
function getStateValue(rootNode, stateNodes) {
  const config = getAllStateNodes(stateNodes);
  const adjList = new Map();
  for (const s of config) {
    if (!adjList.has(s)) {
      adjList.set(s, []);
    }
    if (!s.parent) {
      continue;
    }
    if (!adjList.has(s.parent)) {
      adjList.set(s.parent, []);
    }
    adjList.get(s.parent).push(s);
  }
  const getValueFromAdj = baseNode => {
    const childStateNodes = adjList.get(baseNode);
    if (!childStateNodes) {
      return {}; // todo: fix?
    }
    if (baseNode.type === 'compound') {
      const childStateNode = childStateNodes[0];
      if (!childStateNode) {
        return {};
      }
      if (isAtomicStateNode(childStateNode)) {
        return childStateNode.key;
      }
    }
    const stateValue = {};
    for (const childStateNode of childStateNodes) {
      stateValue[childStateNode.key] = getValueFromAdj(childStateNode);
    }
    return stateValue;
  };
  return getValueFromAdj(rootNode);
}
function isInFinalState(stateNodeSet, stateNode) {
  if (stateNode.type === 'compound') {
    return getChildren(stateNode).some(s => s.type === 'final' && stateNodeSet.has(s));
  }
  if (stateNode.type === 'parallel') {
    return getChildren(stateNode).every(sn => isInFinalState(stateNodeSet, sn));
  }
  return stateNode.type === 'final';
}
const isStateId = str => str[0] === STATE_IDENTIFIER;
function matchesActorSession(event, snapshot, actorId) {
  const child = snapshot.children[actorId];
  if (!child || !('sessionId' in event)) {
    return true;
  }
  // One rule: a ref that knows its incarnation compares it; a remote handle
  // without a host-supplied token (sessionId undefined) defers to the
  // runtime that owns the child.
  return child.sessionId === undefined || child.sessionId === event.sessionId;
}
function getCandidates(stateNode, event) {
  const exactMatches = stateNode.transitions.get(event.type) ?? [];
  const wildcardCandidates = [...stateNode.transitions.keys()].filter(eventDescriptor => eventDescriptor !== event.type && matchesEventDescriptor(event.type, eventDescriptor)).sort((a, b) => b.length - a.length).flatMap(key => stateNode.transitions.get(key));
  return exactMatches.length ? [...exactMatches, ...wildcardCandidates] : wildcardCandidates;
}
function scheduleDelayedEvent(stateNode, timerEvent, resolveEvent, resolveScheduledDelay) {
  const oldEntry = stateNode.entry;
  stateNode.entry = (x, enq) => {
    const result = typeof oldEntry === 'function' ? oldEntry(x, enq) : undefined;
    // The entry context patch is applied by the caller after this wrapper returns.
    const context = result?.context !== undefined ? mergeContextPatch(x.context, result.context) : x.context;
    // Built-in timers have no id: the event identifies them.
    enq.raise(resolveEvent(x), {
      delay: resolveScheduledDelay({
        context,
        event: x.event,
        delays: x.delays,
        input: x.input
      })
    });
    return result;
  };
  const oldExit = stateNode.exit;
  stateNode.exit = (_, enq) => {
    enq.cancel({
      event: getBuiltInTimerIdentity(timerEvent)
    });
    return typeof oldExit === 'function' ? oldExit(_, enq) : undefined;
  };
}

/** All delayed transitions from the config. */
function getDelayedTransitions(stateNode) {
  const afterConfig = stateNode.config.after;
  const timeoutConfig = stateNode.config.timeout;
  const onTimeoutConfig = stateNode.config.onTimeout;
  const invokeDefs = stateNode.invoke.filter(invokeDef => invokeDef.timeout !== undefined);
  if (!afterConfig && timeoutConfig === undefined && invokeDefs.length === 0) {
    return [];
  }
  if (timeoutConfig !== undefined && !onTimeoutConfig) {
    throw new Error(`State "${stateNode.id}" has \`timeout\` but no \`onTimeout\` transition.`);
  }
  {
    for (const invokeDef of invokeDefs) {
      if (!invokeDef.onTimeout) {
        throw new Error(`Invoke on state "${stateNode.id}" has \`timeout\` but no \`onTimeout\` transition.`);
      }
    }
  }

  // Every delayed transition — `after`, state-level `timeout`/`onTimeout`, and
  // invoke-level `timeout`/`onTimeout` — has the same shape: an event raised on
  // entry (and cancelled on exit) plus a transition that catches it. They
  // differ only in the event raised, the transition(s) caught, and whether the
  // delay resolves against the machine's `delays` map (invoke timeouts do not).
  //
  // `xstate.timeout.state` is a dedicated event category so a state-level `timeout`
  // cannot collide with an explicit `after` entry on the same state. Invoke
  // timeouts are scheduled on the enclosing state; completion transitions
  // cancel the timer separately, so it clears even when the parent stays active.
  const sources = [];
  if (afterConfig) {
    for (const key of Object.keys(afterConfig)) {
      const delay = Number.isNaN(+key) ? key : +key;
      sources.push({
        event: createAfterEvent(delay, stateNode.id),
        delay,
        transitions: afterConfig[key],
        fromDelaysMap: true,
        name: `after.${key}`
      });
    }
  }
  if (timeoutConfig !== undefined && onTimeoutConfig) {
    sources.push({
      event: createTimeoutEvent(stateNode.id),
      delay: timeoutConfig,
      transitions: onTimeoutConfig,
      fromDelaysMap: true,
      name: 'onTimeout'
    });
  }
  for (const invokeDef of invokeDefs) {
    sources.push({
      event: createInvokeTimeoutEvent(invokeDef.id),
      resolveEvent: ({
        children
      }) => createInvokeTimeoutEvent(invokeDef.id, children[invokeDef.id]?.sessionId),
      eventMatcher: (event, snapshot) => matchesActorSession(event, snapshot, invokeDef.id),
      delay: invokeDef.timeout,
      transitions: invokeDef.onTimeout,
      fromDelaysMap: false,
      name: 'invoke.onTimeout'
    });
  }

  // `delay` here is the raw config value, retained only as metadata on the
  // transition definition — the live delay is resolved at runtime in the
  // scheduled entry action, so no eager resolution is needed.
  const delayedTransitions = [];
  for (const {
    event,
    resolveEvent,
    eventMatcher,
    delay,
    transitions,
    fromDelaysMap,
    name
  } of sources) {
    scheduleDelayedEvent(stateNode, event, resolveEvent ?? (() => event), x => resolveDelay(delay, fromDelaysMap ? x.delays : {}, {
      context: x.context,
      event: x.event,
      stateNode,
      input: x.input
    }));
    const {
      type: eventType,
      ...eventPattern
    } = event;
    for (const transition of toTransitionConfigArray(transitions, name, stateNode.id)) {
      delayedTransitions.push({
        ...transition,
        matches: {
          ...transition.matches,
          ...Object.fromEntries(Object.entries(eventPattern).filter(([, value]) => value !== undefined))
        },
        event: eventType,
        delay,
        _eventMatcher: eventMatcher
      });
    }
  }
  return delayedTransitions.map(delayedTransition => ({
    ...formatTransition(stateNode, delayedTransition.event, delayedTransition),
    delay: delayedTransition.delay
  }));
}
function formatTransition(stateNode, descriptor, transitionConfig) {
  const removedKey = getRemovedTransitionKey(transitionConfig);
  if (removedKey) {
    throw new Error(`Transition "${descriptor || 'always'}" in state "${stateNode.id}" uses ${removedKey}, which was removed in v6. Use a transition function.` );
  }
  const normalizedTarget = normalizeTarget(transitionConfig.target);
  const reenter = transitionConfig.reenter ?? false;
  const target = resolveTarget(stateNode, normalizedTarget);
  assertLegalTargetSet(stateNode, target);
  const transition = {
    ...transitionConfig,
    target,
    source: stateNode,
    reenter,
    eventType: descriptor,
    toJSON: () => transitionDefinitionToJSON(transition)
  };
  return transition;
}
function transitionDefinitionToJSON(transition) {
  const {
    definition: _,
    ...serializableTransition
  } = transition;
  return {
    ...serializableTransition,
    source: `#${transition.source.id}`,
    target: transition.target?.map(target => `#${target.id}`)
  };
}

/**
 * Returns the v5 key of a transition object that v6 would misread, in every
 * build: `cond` is never read, so the transition would always be taken,
 * transition `actions` would not run as written, and only a function `guard`
 * can be called. Development builds explain each key earlier, in
 * `diagnoseAuthorConfig`. Compiled configs (JSON, SCXML) never set them.
 */
function getRemovedTransitionKey(transitionConfig) {
  const {
    cond,
    actions,
    guard
  } = transitionConfig;
  if (cond !== undefined) {
    return '"cond"';
  }
  if (actions !== undefined) {
    return '"actions"';
  }
  if (guard !== undefined && typeof guard !== 'function') {
    return 'an object-form "guard"';
  }
  return undefined;
}
function isStateNodeDescendantOf(stateNode, ancestor) {
  for (let current = stateNode.parent; current; current = current.parent) {
    if (current === ancestor) {
      return true;
    }
  }
  return false;
}
function getLeastCommonStateNodeAncestor(left, right) {
  const leftAncestors = new Set();
  for (let current = left; current; current = current.parent) {
    leftAncestors.add(current);
  }
  for (let current = right; current; current = current.parent) {
    if (leftAncestors.has(current)) {
      return current;
    }
  }
  return undefined;
}
function assertLegalTargetSet(source, targets) {
  if (!targets || targets.length < 2) {
    return;
  }
  for (let leftIndex = 0; leftIndex < targets.length; leftIndex++) {
    for (let rightIndex = leftIndex + 1; rightIndex < targets.length; rightIndex++) {
      const left = targets[leftIndex];
      const right = targets[rightIndex];
      const commonAncestor = getLeastCommonStateNodeAncestor(left, right);
      if (left === right || isStateNodeDescendantOf(left, right) || isStateNodeDescendantOf(right, left) || commonAncestor?.type !== 'parallel') {
        throw new Error(`Invalid transition definition for state node '${source.id}': target set is not a legal SCXML configuration.` );
      }
    }
  }
}

/**
 * Collects route transitions from all descendants with explicit IDs. Called
 * once on the root node to avoid O(N²) repeated traversals.
 */
function formatRouteTransitions(rootStateNode) {
  const routeTransitions = [];
  const collectRoutes = states => {
    Object.values(states).forEach(sn => {
      if (sn.config.route && sn.config.id) {
        const routeId = sn.config.id;
        const routeConfig = sn.config.route;
        const routeMatches = ({
          event
        }) => event.to === `#${routeId}`;
        if (typeof routeConfig === 'function') {
          // Transition-style route: the function is the guard and resolver.
          // Returning undefined/false blocks the route; returning true or a
          // config object allows it.
          routeTransitions.push(formatTransition(rootStateNode, 'xstate.route', {
            guard: routeMatches,
            to: args => {
              const result = routeConfig(args);
              if (!result) {
                return undefined;
              }
              return {
                ...(result === true ? {} : result),
                target: `#${routeId}`
              };
            }
          }));
          if (sn.states) {
            collectRoutes(sn.states);
          }
          return;
        }
        const {
          guard: _guard,
          ...routeOptions
        } = routeConfig;
        const transition = {
          ...routeOptions,
          guard: routeMatches,
          target: `#${routeId}`
        };
        routeTransitions.push(formatTransition(rootStateNode, 'xstate.route', transition));
      }
      if (sn.states) {
        collectRoutes(sn.states);
      }
    });
  };
  collectRoutes(rootStateNode.states);
  if (routeTransitions.length > 0) {
    rootStateNode.transitions.set('xstate.route', routeTransitions);
  }
}
function resolveTarget(stateNode, targets) {
  if (targets === undefined) {
    // an undefined target signals that the state node should not transition from that state when receiving that event
    return undefined;
  }
  return targets.map(target => {
    if (typeof target !== 'string') {
      return target;
    }
    if (isStateId(target)) {
      return stateNode.machine.getStateNodeById(target);
    }
    const isInternalTarget = target[0] === STATE_DELIMITER;
    // If internal target is defined on machine,
    // do not include machine key on target
    if (isInternalTarget && !stateNode.parent) {
      return getStateNodeByPath(stateNode, target.slice(1));
    }
    const resolvedTarget = isInternalTarget ? stateNode.key + target : target;
    if (stateNode.parent) {
      try {
        const targetStateNode = getStateNodeByPath(stateNode.parent, resolvedTarget);
        return targetStateNode;
      } catch (err) {
        throw new Error(`Invalid transition definition for state node '${stateNode.id}':\n${err.message}` );
      }
    } else {
      throw new Error(`Invalid target: "${target}" is not a valid target from the root node. Did you mean ".${target}"?` );
    }
  });
}
function resolveHistoryDefaultTransition(stateNode) {
  const normalizedTarget = normalizeTarget(stateNode.config.target);
  if (!normalizedTarget) {
    if (stateNode.parent.type === 'parallel') {
      return {
        target: [stateNode.parent],
        source: stateNode,
        reenter: false,
        eventType: ''
      };
    }
    return stateNode.parent.initial;
  }
  const target = normalizedTarget.map(t => typeof t === 'string' ? getStateNodeByPath(stateNode.parent, t) : t);
  assertLegalTargetSet(stateNode, target);
  return {
    target,
    source: stateNode,
    reenter: false,
    eventType: '',
    to: stateNode.config._historyDefaultTransition
  };
}
function isHistoryNode(stateNode) {
  return stateNode.type === 'history';
}

/**
 * Returns the state nodes active when `stateNode` is entered by default: the
 * node, its initial descendants, and their ancestors below it.
 *
 * @experimental
 */
function getInitialStateNodes(stateNode) {
  const set = new Set();
  function iter(descStateNode) {
    if (set.has(descStateNode)) {
      return;
    }
    set.add(descStateNode);
    if (descStateNode.type === 'compound') {
      for (const target of descStateNode.initial.target ?? []) {
        iter(target);
      }
    } else if (descStateNode.type === 'parallel') {
      for (const child of getChildren(descStateNode)) {
        iter(child);
      }
    }
  }
  iter(stateNode);
  for (const initialState of set) {
    for (const ancestor of getProperAncestors(initialState, stateNode)) {
      set.add(ancestor);
    }
  }
  return set;
}

/** Returns the child state node from its relative `stateKey`, or throws. */
function getStateNode(stateNode, stateKey) {
  const result = stateNode.states?.[stateKey];
  if (!result) {
    throw new Error(stateNode.states ? `Child state '${stateKey}' does not exist on '${stateNode.id}'` : `Unable to retrieve child state '${stateKey}' from '${stateNode.id}'; no child states exist.` );
  }
  return result;
}

/**
 * Returns the relative state node from the given `statePath`, or throws.
 *
 * @param statePath The string or string array relative path to the state node.
 */
function getStateNodeByPath(stateNode, statePath) {
  // `#id` is an exact id lookup, never an id followed by a path.
  if (typeof statePath === 'string' && isStateId(statePath)) {
    return stateNode.machine.getStateNodeById(statePath);
  }
  const arrayStatePath = toStatePath(statePath).slice();
  let currentStateNode = stateNode;
  while (arrayStatePath.length) {
    const key = arrayStatePath.shift();
    if (!key.length) {
      break;
    }
    currentStateNode = getStateNode(currentStateNode, key);
  }
  return currentStateNode;
}

/**
 * Returns the state nodes represented by the current state value.
 *
 * @param stateValue The state value or State instance
 * @public
 */
function getStateNodes(stateNode, stateValue) {
  if (typeof stateValue === 'string') {
    const childStateNode = stateNode.states[stateValue];
    if (!childStateNode) {
      throw new Error(`State '${stateValue}' does not exist on '${stateNode.id}'` );
    }
    return [stateNode, childStateNode];
  }
  const childStateKeys = Object.keys(stateValue);
  const childStateNodes = new Array(childStateKeys.length);
  const allStateNodes = [stateNode.machine.root, stateNode];
  for (let i = 0; i < childStateKeys.length; i++) {
    const subStateNode = getStateNode(stateNode, childStateKeys[i]);
    childStateNodes[i] = subStateNode;
    allStateNodes.push(subStateNode);
  }
  for (let i = 0; i < childStateKeys.length; i++) {
    allStateNodes.push(...getStateNodes(childStateNodes[i], stateValue[childStateKeys[i]]));
  }
  return allStateNodes;
}
function selectEventTransitions(root, snapshot, event, actorScope, selectionResults) {
  const transitions = [];
  let checked;
  function selectFromLeaf(leaf) {
    // A previous leaf already selected at a shared ancestor or searched
    // above it. In either case, there is no need to evaluate it again.
    for (let node = leaf; node && !checked?.has(node); node = node.parent) {
      checked?.add(node);
      const selected = node.next(snapshot, event, actorScope, selectionResults);
      if (selected?.length) {
        transitions.push(...selected);
        break;
      }
    }
  }
  function visit(node, value) {
    if (typeof value === 'string') {
      selectFromLeaf(getStateNode(node, value));
      return;
    }
    const keys = Object.keys(value);
    if (keys.length === 0) {
      selectFromLeaf(node);
      return;
    }
    if (keys.length > 1) {
      checked ??= new Set();
      keys.sort((a, b) => getStateNode(node, a).order - getStateNode(node, b).order);
    }
    for (const key of keys) {
      visit(getStateNode(node, key), value[key]);
    }
  }
  visit(root, snapshot.value);
  return transitions;
}
function isDescendant(childStateNode, parentStateNode) {
  let marker = childStateNode;
  while (marker.parent && marker.parent !== parentStateNode) {
    marker = marker.parent;
  }
  return marker.parent === parentStateNode;
}
function hasDescendantState(stateNodes, parentStateNode) {
  for (const stateNode of stateNodes) {
    if (isDescendant(stateNode, parentStateNode)) {
      return true;
    }
  }
  return false;
}
function hasIntersection(s1, s2) {
  const s1Size = s1 instanceof Set ? s1.size : Array.isArray(s1) ? s1.length : undefined;
  const s2Size = s2 instanceof Set ? s2.size : Array.isArray(s2) ? s2.length : undefined;
  if (s1Size !== undefined && s2Size !== undefined && s2Size < s1Size) {
    [s1, s2] = [s2, s1];
  }
  const set1 = s1 instanceof Set ? s1 : new Set(s1);
  for (const item of s2) {
    if (set1.has(item)) {
      return true;
    }
  }
  return false;
}
function selectNonConflictingTransitions(transitions, snapshot, event, actorScope, selectionResults) {
  return removeConflictingTransitions(transitions, new Set(snapshot.nodes), snapshot, createTransitionResultResolver(snapshot, event, actorScope, false, selectionResults));
}
function removeConflictingTransitions(enabledTransitions, stateNodeSet, snapshot, resolveTransition) {
  const filteredTransitions = new Set();
  const exitSets = new Map();
  const getExitSet = transition => {
    let exitSet = exitSets.get(transition);
    if (!exitSet) {
      exitSet = computeExitSet([transition], stateNodeSet, snapshot, resolveTransition);
      exitSets.set(transition, exitSet);
    }
    return exitSet;
  };
  for (const t1 of enabledTransitions) {
    let t1Preempted = false;
    const transitionsToRemove = new Set();
    for (const t2 of filteredTransitions) {
      if (hasIntersection(getExitSet(t1), getExitSet(t2))) {
        if (isDescendant(t1.source, t2.source)) {
          transitionsToRemove.add(t2);
        } else {
          t1Preempted = true;
          break;
        }
      }
    }
    if (!t1Preempted) {
      for (const t3 of transitionsToRemove) {
        filteredTransitions.delete(t3);
      }
      filteredTransitions.add(t1);
    }
  }
  return Array.from(filteredTransitions);
}
function createTransitionResultResolver(snapshot, event, actorScope, resolveActions, selectionResults) {
  let cache;
  return (transition, applied) => {
    if (!transition.to && !applied) {
      // An object transition's targets are static, so reading them must not
      // run its `context` and `input` mappers
      return {
        targets: transition.target,
        context: undefined,
        reenter: transition.reenter,
        actions: undefined,
        internalEvents: undefined,
        input: undefined
      };
    }
    let result = cache?.get(transition);
    if (!result) {
      result = getTransitionResult(transition, snapshot, event, actorScope, {
        resolveActions,
        selectionResult: selectionResults?.get(transition)
      });
      (cache ??= new Map()).set(transition, result);
    }
    return result;
  };
}
function getEffectiveTargetStates(transition, historyValue, resolveTransition) {
  const {
    targets
  } = resolveTransition(transition);
  if (!targets) {
    return [];
  }
  const targetSet = new Set();
  for (const targetNode of targets) {
    if (isHistoryNode(targetNode)) {
      if (historyValue[targetNode.id]) {
        for (const node of historyValue[targetNode.id]) {
          targetSet.add(node);
        }
      } else {
        for (const node of getEffectiveTargetStates(resolveHistoryDefaultTransition(targetNode), historyValue, resolveTransition)) {
          targetSet.add(node);
        }
      }
    } else {
      targetSet.add(targetNode);
    }
  }
  return [...targetSet];
}

/**
 * Narrows a parallel domain to the single child region that contains every
 * effective target, so that a transition confined to one region does not exit
 * (and reset) its sibling regions.
 */
function narrowParallelDomain(domain, targetStates) {
  let narrowed = domain;
  while (narrowed.type === 'parallel') {
    const region = getChildren(narrowed).find(child => targetStates.every(target => target === child || isDescendant(target, child)));
    if (!region) {
      break;
    }
    narrowed = region;
  }
  return narrowed;
}
function getTransitionDomain(transition, historyValue, resolveTransition) {
  const targetStates = getEffectiveTargetStates(transition, historyValue, resolveTransition);
  const {
    targets,
    reenter
  } = resolveTransition(transition);
  if (transition._transitionDomain) {
    if (transition._transitionDomain === 'internal' && transition.source.type === 'compound' && targetStates.every(target => isDescendant(target, transition.source))) {
      return transition.source;
    }
    const [head, ...tail] = targetStates.concat(transition.source);
    for (const ancestor of getProperAncestors(head, undefined)) {
      if (ancestor.type === 'compound' && tail.every(stateNode => isDescendant(stateNode, ancestor))) {
        return ancestor;
      }
    }
    return;
  }

  // A history target that restores the source itself must exit and reenter
  // the source (SCXML domain = the source's ancestor), unlike a plain
  // non-reentering self-target: the enter set restores the stored
  // configuration from outside the source, so the exit set must match or the
  // source's invoked actors are re-created without being stopped.
  const restoresSourceViaHistory = targets?.some(isHistoryNode) && targetStates.some(target => target === transition.source);
  if (!restoresSourceViaHistory && targetStates.every(target => target === transition.source || isDescendant(target, transition.source))) {
    // Targets are contained within the source. A reentering transition
    // exits and reenters the source itself; otherwise the domain narrows
    // past parallel nodes so sibling regions are left untouched.
    return reenter ? transition.source : narrowParallelDomain(transition.source, targetStates);
  }
  const sourceAndTargets = targetStates.concat(transition.source);
  const [head, ...tail] = sourceAndTargets;
  // Find the least common ancestor (LCA) of the source and effective targets.
  for (const ancestor of getProperAncestors(head, undefined)) {
    if (tail.every(sn => isDescendant(sn, ancestor))) {
      if (ancestor.type === 'parallel' && narrowParallelDomain(ancestor, sourceAndTargets) === ancestor) {
        // SCXML includes the parallel state in the exit set when a transition
        // crosses its regions.
        return getProperAncestors(ancestor, undefined).find(parent => parent.type === 'compound');
      }
      return reenter ? ancestor : narrowParallelDomain(ancestor, targetStates);
    }
  }

  // at this point we know that it's a root transition since LCA couldn't be found
  if (reenter) {
    return;
  }
  return narrowParallelDomain(transition.source.machine.root, targetStates);
}
function computeExitSet(transitions, stateNodeSet, snapshot, resolveTransition) {
  const statesToExit = new Set();
  for (const transition of transitions) {
    const {
      targets,
      reenter
    } = resolveTransition(transition);
    if (targets?.length) {
      const domain = getTransitionDomain(transition, snapshot.historyValue, resolveTransition);
      if (reenter && transition.source === domain) {
        statesToExit.add(domain);
      }
      for (const stateNode of stateNodeSet) {
        if (isDescendant(stateNode, domain)) {
          statesToExit.add(stateNode);
        }
      }
    }
  }
  return [...statesToExit];
}
function initialMicrostep(root, preInitialState, actorScope, initEvent, internalQueue) {
  root.machine._microstepHooks?.begin(actorScope.self);
  const initialStateNodes = [...getInitialStateNodes(root)];
  const statesForDefaultEntry = new Set();
  const collectDefaultEntryStates = stateNode => {
    if (stateNode.type === 'compound') {
      statesForDefaultEntry.add(stateNode);
      for (const target of stateNode.initial.target ?? []) {
        collectDefaultEntryStates(target);
      }
    } else if (stateNode.type === 'parallel') {
      for (const child of getChildren(stateNode)) {
        collectDefaultEntryStates(child);
      }
    }
  };
  collectDefaultEntryStates(root);
  return microstep([{
    target: initialStateNodes.filter(stateNode => !initialStateNodes.some(other => other !== stateNode && isDescendant(other, stateNode))),
    source: root,
    reenter: true,
    eventType: null,
    toJSON: null,
    _statesForDefaultEntry: [...statesForDefaultEntry]
  }], preInitialState, actorScope, initEvent, true, internalQueue);
}

/**
 * Computes the states that `transitions` enter (SCXML `computeEntrySet`).
 * `domainHistoryValue` resolves transition domains; `historyValue` resolves
 * the history targets that are entered.
 */
function computeEntrySet(transitions, domainHistoryValue, historyValue, resolveTransition, isActive) {
  const statesToEnter = new Set();
  // those are states that were directly targeted or indirectly targeted by the explicit target
  // in other words, those are states for which initial actions should be executed
  // when we target `#deep_child` initial actions of its ancestors shouldn't be executed
  const statesForDefaultEntry = new Set();
  const historyDefaultsByParent = new Map();
  const addAncestorStatesToEnter = (ancestors, reentrancyDomain) => {
    for (const anc of ancestors) {
      if (!reentrancyDomain || isDescendant(anc, reentrancyDomain)) {
        statesToEnter.add(anc);
      }
      if (anc.type === 'parallel') {
        for (const child of getChildren(anc)) {
          if (!hasDescendantState(statesToEnter, child)) {
            statesToEnter.add(child);
            addDescendantStatesToEnter(child);
          }
        }
      }
    }
  };
  const addDescendantStatesToEnter = stateNode => {
    if (isHistoryNode(stateNode)) {
      if (historyValue[stateNode.id]) {
        const historyStateNodes = historyValue[stateNode.id];
        for (const s of historyStateNodes) {
          statesToEnter.add(s);
          addDescendantStatesToEnter(s);
        }
        for (const s of historyStateNodes) {
          addAncestorStatesToEnter(getProperAncestors(s, stateNode.parent), undefined);
        }
      } else {
        const historyDefaultTransition = resolveHistoryDefaultTransition(stateNode);
        const historyParent = stateNode.parent;
        if (historyDefaultTransition === historyParent.initial) {
          statesForDefaultEntry.add(historyParent);
        } else {
          const defaults = historyDefaultsByParent.get(historyParent) ?? [];
          defaults.push(historyDefaultTransition);
          historyDefaultsByParent.set(historyParent, defaults);
        }
        const {
          targets
        } = resolveTransition(historyDefaultTransition);
        for (const s of targets ?? []) {
          statesToEnter.add(s);
          addDescendantStatesToEnter(s);
        }
        for (const s of targets ?? []) {
          addAncestorStatesToEnter(getProperAncestors(s, stateNode.parent), undefined);
        }
      }
      return;
    }
    if (stateNode.type === 'compound') {
      const initialStates = resolveTransition(stateNode.initial).targets ?? [];
      for (const initialState of initialStates) {
        if (!isHistoryNode(initialState)) {
          statesToEnter.add(initialState);
        }
      }
      statesForDefaultEntry.add(stateNode);
      for (const initialState of initialStates) {
        addDescendantStatesToEnter(initialState);
      }
      for (const initialState of initialStates) {
        addAncestorStatesToEnter(getProperAncestors(initialState, stateNode), undefined);
      }
      return;
    }
    if (stateNode.type === 'parallel') {
      for (const child of getChildren(stateNode)) {
        if (!hasDescendantState(statesToEnter, child)) {
          statesToEnter.add(child);
          statesForDefaultEntry.add(child);
          addDescendantStatesToEnter(child);
        }
      }
    }
  };
  const enteredTargetsByTransition = new Map();
  for (const transition of transitions) {
    const domain = getTransitionDomain(transition, domainHistoryValue, resolveTransition);
    const {
      targets,
      reenter
    } = resolveTransition(transition);
    const enteredTargets = new Set();
    enteredTargetsByTransition.set(transition, enteredTargets);
    for (const targetNode of targets ?? []) {
      if (!isHistoryNode(targetNode) && (transition.source !== targetNode || transition.source !== domain || reenter) && !(targetNode === domain && !targetNode.parent && isActive(targetNode))) {
        enteredTargets.add(targetNode);
        statesToEnter.add(targetNode);
        statesForDefaultEntry.add(targetNode);
      }
      addDescendantStatesToEnter(targetNode);
    }
    const targetStates = getEffectiveTargetStates(transition, historyValue, resolveTransition);
    for (const s of targetStates) {
      const ancestors = getProperAncestors(s, domain);
      if (domain?.type === 'parallel') {
        ancestors.push(domain);
      }
      addAncestorStatesToEnter(ancestors, !transition.source.parent && reenter ? undefined : domain);
    }
    if (targets?.length && reenter && domain === transition.source) {
      // A reentering transition whose domain is its own source exits and
      // reenters the source, so the source must be entered explicitly —
      // it has no ancestor inside the domain to add it.
      statesToEnter.add(transition.source);
    }
  }
  return {
    statesToEnter,
    statesForDefaultEntry,
    historyDefaultsByParent,
    enteredTargetsByTransition
  };
}
const resolveStaticTransition = transition => ({
  targets: transition.target,
  context: undefined,
  reenter: transition.reenter,
  actions: undefined,
  internalEvents: undefined,
  input: undefined
});

/**
 * Returns the state nodes that `transition` enters, including the default
 * descendants and the ancestors it enters, without running it. The
 * transition's `target` and `reenter` are used as given, so pass a resolved
 * transition, such as one returned by `getMicrosteps()`, for a function
 * transition. History targets resolve from `historyValue`, which defaults to
 * no recorded history.
 *
 * @experimental
 */
function getTransitionEntrySet(transition, historyValue = {}) {
  return [...computeEntrySet([transition], historyValue, historyValue, resolveStaticTransition,
  // A transition runs while the machine, and so its root, is active.
  () => true).statesToEnter];
}

/** https://www.w3.org/TR/scxml/#microstepProcedure */
function microstep(transitions, currentSnapshot, actorScope, event, isInitial, internalQueue, selectionResults) {
  const executableActions = [];
  const internalEvents = currentSnapshot.machine._microstepHooks?.drain(actorScope.self);
  if (internalEvents?.length) {
    internalQueue.push(...internalEvents);
  }
  if (!transitions.length) {
    return [currentSnapshot, executableActions];
  }
  {
    const mutStateNodeSet = new Set(currentSnapshot.nodes);
    let historyValue = currentSnapshot.historyValue;
    const originalContext = currentSnapshot.context;
    const filteredTransitions = transitions.length === 1 ? transitions : removeConflictingTransitions(transitions, mutStateNodeSet, currentSnapshot, createTransitionResultResolver(currentSnapshot, event, actorScope, false, selectionResults));
    const getCurrentTransitionResult = createTransitionResultResolver(currentSnapshot, event, actorScope, true, selectionResults);
    const changesState = filteredTransitions.some(transition => {
      const {
        targets,
        reenter
      } = getCurrentTransitionResult(transition);
      return !!targets?.length || !!reenter;
    });
    const getStateActionsAndContext = (transitionFn, context, children, input, kind, stateNode) => {
      const actions = [];
      const internalEvents = [];
      let updatedContext;
      const enqueue = createTransitionEnqueue(actorScope, actions, internalEvents, {
        registeredActors: currentSnapshot.machine.sources.actors,
        actorSubscriptions: true
      });
      const args = isLazyActorScope(actorScope) ? withActorScope({
        context,
        event,
        output: getEventOutput(event),
        children,
        actions: currentSnapshot.machine.sources.actions,
        actors: currentSnapshot.machine.sources.actors,
        guards: currentSnapshot.machine.sources.guards,
        delays: currentSnapshot.machine.sources.delays,
        input,
        stateNode
      }, actorScope) : {
        context,
        event,
        output: getEventOutput(event),
        parent: actorScope.self._parent,
        self: actorScope.self,
        children,
        system: actorScope.system,
        actions: currentSnapshot.machine.sources.actions,
        actors: currentSnapshot.machine.sources.actors,
        guards: currentSnapshot.machine.sources.guards,
        delays: currentSnapshot.machine.sources.delays,
        input,
        stateNode
      };
      try {
        const res = transitionFn(args, enqueue);
        assertSyncTransitionResult(res, event, stateNode.id, kind);
        if (res?.context !== undefined) {
          updatedContext = mergeContextPatch(context, res.context);
        }
        return [actions, updatedContext, internalEvents, res?.children];
      } catch (error) {
        discardSpawnedActors(actorScope);
        throw error;
      } finally {
        closeTransitionEnqueue(enqueue);
      }
    };
    let nextState = currentSnapshot;
    const getInvokeStopActions = (stateNode, children) => {
      const actions = [];
      const enqueue = createTransitionEnqueue(actorScope, actions, []);
      for (const invokeDef of stateNode.invoke) {
        const child = children[invokeDef.id];
        if (child) {
          enqueue.stop(child);
        }
      }
      return actions;
    };
    const exitStates = () => {
      const statesToExit = computeExitSet(filteredTransitions, mutStateNodeSet, currentSnapshot, getCurrentTransitionResult);
      statesToExit.sort((a, b) => b.order - a.order);
      let changedHistory;
      const currentStateNodes = [...mutStateNodeSet];

      // From SCXML algorithm: https://www.w3.org/TR/scxml/#exitStates
      for (const exitStateNode of statesToExit) {
        for (const historyNode of Object.values(exitStateNode.states)) {
          if (historyNode.type !== 'history') {
            continue;
          }
          const predicate = historyNode.history === 'deep' ? sn => isAtomicStateNode(sn) && isDescendant(sn, exitStateNode) : sn => sn.parent === exitStateNode;
          changedHistory ??= {
            ...historyValue
          };
          changedHistory[historyNode.id] = currentStateNodes.filter(predicate);
        }
      }
      for (const exitStateNode of statesToExit) {
        const stateInput = getStateInput(currentSnapshot, exitStateNode.id);
        const [exitActions, nextContext, internalEvents, nextChildren] = exitStateNode.exit ? getStateActionsAndContext(exitStateNode.exit, nextState.context, nextState.children, stateInput, 'exit', exitStateNode) : [[], undefined, undefined, undefined];
        if (internalEvents?.length) {
          internalQueue.push(...internalEvents);
        }
        if (nextContext || nextChildren) {
          nextState = cloneMachineSnapshot(nextState, {
            ...(nextContext ? {
              context: nextContext
            } : {}),
            ...(nextChildren ? {
              children: nextChildren
            } : {})
          });
        }
        const [resolvedState, resolvedActions] = resolveActionsWithContext(nextState, event, actorScope, exitActions);
        nextState = resolvedState;
        executableActions.push(...resolvedActions);
        const invokeStopActions = getInvokeStopActions(exitStateNode, nextState.children);
        if (invokeStopActions.length) {
          const [stoppedState, stopEffects] = resolveActionsWithContext(nextState, event, actorScope, invokeStopActions);
          nextState = stoppedState;
          executableActions.push(...stopEffects);
        }
        mutStateNodeSet.delete(exitStateNode);
      }
      historyValue = changedHistory || historyValue;
    };

    // Exit states
    if (!isInitial && changesState) {
      exitStates();
    }
    let context = nextState.context;
    const transitionActions = [];
    const internalEvents = [];
    const resolvedTransitions = [];
    for (const t of filteredTransitions) {
      const res = getCurrentTransitionResult(t, true);
      if (t.to) {
        const resolvedTransition = {
          ...t,
          target: res.targets,
          reenter: res.reenter ?? t.reenter,
          definition: t
        };
        resolvedTransition.toJSON = () => transitionDefinitionToJSON(resolvedTransition);
        resolvedTransitions.push(resolvedTransition);
      } else {
        resolvedTransitions.push(t);
      }
      if (res.context !== undefined) {
        context = mergeContextPatch(context, res.context);
      }
      if (res.actions) {
        transitionActions.push(...res.actions);
      }
      if (res.internalEvents) {
        internalEvents.push(...res.internalEvents);
      }
    }
    if (internalEvents.length) {
      internalQueue.push(...internalEvents);
    }
    const enterStates = () => {
      const getMachineOutput = rootCompletionNode => {
        const rootNode = nextState.machine.root;
        let completionOutput;
        if (rootCompletionNode.output !== undefined && rootCompletionNode.parent) {
          const rootDoneEvent = internalQueue.find(e => e.type === 'xstate.done.state' && e.stateId === rootNode.id);
          completionOutput = rootDoneEvent && rootCompletionNode.parent === rootNode ? rootDoneEvent.output : resolveOutput(rootCompletionNode.output, nextState.context, event, actorScope.self, stateInputMap[rootCompletionNode.id]);
        } else if (rootCompletionNode.type === 'parallel') {
          const parallelDoneEvent = internalQueue.find(e => e.type === 'xstate.done.state' && e.stateId === rootCompletionNode.id);
          completionOutput = parallelDoneEvent?.output;
        }
        if (rootNode.output === undefined) {
          return rootCompletionNode.parent === rootNode ? completionOutput : undefined;
        }
        return resolveOutput(rootNode.output, nextState.context, createDoneStateEvent(rootCompletionNode.id, completionOutput), actorScope.self);
      };
      const {
        statesToEnter,
        statesForDefaultEntry,
        historyDefaultsByParent,
        enteredTargetsByTransition
      } = computeEntrySet(filteredTransitions, currentSnapshot.historyValue, historyValue, getCurrentTransitionResult, stateNode => mutStateNodeSet.has(stateNode));
      if (isInitial) {
        for (const stateNode of filteredTransitions[0]._statesForDefaultEntry ?? [currentSnapshot.machine.root]) {
          statesForDefaultEntry.add(stateNode);
        }
      }

      // Keep only the inputs of states still active after exiting, so exited
      // (and re-entered) states never see a stale input.
      const stateInputMap = {};
      let stateInputsChanged = false;
      const activeIds = new Set([...mutStateNodeSet].map(sn => sn.id));
      for (const [id, input] of Object.entries(currentSnapshot._stateInputs ?? {})) {
        if (activeIds.has(id)) {
          stateInputMap[id] = input;
        } else {
          stateInputsChanged = true;
        }
      }
      for (const transition of filteredTransitions) {
        const {
          targets,
          input
        } = getCurrentTransitionResult(transition, true);
        if (input && targets) {
          for (const targetNode of targets.filter(targetNode => enteredTargetsByTransition.get(transition)?.has(targetNode))) {
            stateInputMap[targetNode.id] = input;
            stateInputsChanged = true;
          }
        }
      }
      const completedNodes = new Set();
      const root = currentSnapshot.machine.root;
      const defaultOnlyRoot = (statesForDefaultEntry.has(root) || historyDefaultsByParent.has(root)) && !statesToEnter.has(root);
      for (const stateNodeToEnter of [...statesToEnter, ...(defaultOnlyRoot ? [root] : [])].sort((a, b) => a.order - b.order)) {
        const entering = statesToEnter.has(stateNodeToEnter);
        mutStateNodeSet.add(stateNodeToEnter);
        const actions = [];
        // Read the children for each state: the entry actions of the states
        // entered before this one may have spawned or stopped children.
        let children = nextState.children;

        // Final states are inert, so (as in SCXML) their invocations never
        // start.
        const pendingInvokes = [];
        const stateInput = stateInputMap[stateNodeToEnter.id];
        try {
          for (const invokeDef of !entering || stateNodeToEnter.type === 'final' ? [] : stateNodeToEnter.invoke) {
            let src = invokeDef.logic;
            if (typeof src === 'function') {
              src = src({
                actors: currentSnapshot.machine.sources.actors,
                context: nextState.context,
                event,
                self: actorScope.self
              });
            }
            const logic = typeof src === 'string' ? currentSnapshot.machine.sources.actors[src] : src;
            if (!logic) {
              throw new Error(isDevelopment ? `Actor logic '${typeof src === 'string' ? src : 'inline'}' not implemented in ${describeMachine(currentSnapshot.machine.id)}` : xstateError(15, typeof src === 'string' ? src : 'inline'));
            }
            assertChildIdFree(actorScope, invokeDef.id);
            const actor = createChildActorRef(actorScope, logic, {
              ...invokeDef,
              // A `src` function may return a registered key, which persists.
              src: typeof src === 'string' ? src : undefined,
              input: undefined,
              _deferInitialization: true,
              parent: actorScope.self,
              syncSnapshot: !!invokeDef.onSnapshot
            });
            // Persistence restores a source-less child through its invoke
            // definition only when the invoke created it.
            actor._invoked = true;
            pendingInvokes.push({
              actor,
              input: invokeDef.input
            });
            actions.push({
              action: builtInActions['@xstate.spawn'],
              args: [actor]
            });
            if (invokeDef.id) {
              children = {
                ...children,
                [invokeDef.id]: actor
              };
            }
          }
          if (pendingInvokes.length) {
            nextState = cloneMachineSnapshot(nextState, {
              children
            });
          }
          let context = nextState.context;
          let contextChangedByEntry = false;
          if (entering && stateNodeToEnter.entry) {
            const [resultActions, nextContext, nextInternalEvents, nextChildren] = getStateActionsAndContext(stateNodeToEnter.entry, context, children, stateInput, 'entry', stateNodeToEnter);
            actions.push(...resultActions);
            if (nextInternalEvents?.length) {
              internalQueue.push(...nextInternalEvents);
            }
            if (nextContext) {
              context = nextContext;
              contextChangedByEntry = true;
            }
            if (nextChildren) {
              nextState = cloneMachineSnapshot(nextState, {
                children: nextChildren
              });
            }
          }
          if (contextChangedByEntry) {
            nextState = cloneMachineSnapshot(nextState, {
              context
            });
          }

          // Entry can address reserved refs. Initialize them only after its
          // context patch, before resolving the queued sends and listeners.
          for (const {
            actor,
            input
          } of pendingInvokes) {
            actorScope.system.initializeActorRef(actor, typeof input === 'function' ? input({
              self: actorScope.self,
              context: nextState.context,
              event,
              input: stateInput,
              output: getEventOutput(event)
            }) : input);
          }
        } catch (error) {
          discardSpawnedActors(actorScope);
          throw error;
        }
        const historyDefaults = historyDefaultsByParent.get(stateNodeToEnter);
        const defaultTransitions = statesForDefaultEntry.has(stateNodeToEnter) ? [stateNodeToEnter.initial, ...(historyDefaults ?? [])] : historyDefaults;
        if (defaultTransitions) {
          for (const defaultTransition of defaultTransitions) {
            const {
              actions: initialActions,
              context: initialContext,
              input: initialInput,
              internalEvents: initialInternalEvents
            } = getTransitionResult(defaultTransition, nextState, event, actorScope);
            if (initialActions) {
              actions.push(...initialActions);
            }
            if (initialInternalEvents?.length) {
              internalQueue.push(...initialInternalEvents);
            }
            if (initialContext !== undefined) {
              nextState = cloneMachineSnapshot(nextState, {
                context: mergeContextPatch(nextState.context, initialContext)
              });
            }
            if (initialInput && defaultTransition.target) {
              for (const targetNode of defaultTransition.target) {
                stateInputMap[targetNode.id] = initialInput;
                stateInputsChanged = true;
              }
            }
          }
        }
        const [resolvedState, resolvedActions] = resolveActionsWithContext(nextState, event, actorScope, actions);
        nextState = resolvedState;
        actions.length = 0;
        executableActions.push(...resolvedActions);
        if (stateNodeToEnter.type !== 'final') {
          continue;
        }
        const parent = stateNodeToEnter.parent;
        let ancestorMarker = parent?.type === 'parallel' ? parent : parent?.parent;
        let rootCompletionNode = ancestorMarker || stateNodeToEnter;
        if (parent?.type === 'compound') {
          internalQueue.push(createDoneStateEvent(parent.id, stateNodeToEnter.output !== undefined ? resolveOutput(stateNodeToEnter.output, nextState.context, event, actorScope.self, stateInput) : undefined));
        }
        while (ancestorMarker?.type === 'parallel' && !completedNodes.has(ancestorMarker) && isInFinalState(mutStateNodeSet, ancestorMarker)) {
          completedNodes.add(ancestorMarker);
          const regionOutput = {};
          for (const region of getChildren(ancestorMarker)) {
            if (region.type === 'final') {
              regionOutput[region.key] = region.output !== undefined ? resolveOutput(region.output, nextState.context, event, actorScope.self, stateInputMap[region.id]) : undefined;
              continue;
            }
            if (region.type === 'parallel') {
              const regionDoneEvent = internalQueue.find(e => e.type === 'xstate.done.state' && e.stateId === region.id);
              regionOutput[region.key] = regionDoneEvent?.output;
              continue;
            }
            const finalChild = getChildren(region).find(s => s.type === 'final' && mutStateNodeSet.has(s));
            regionOutput[region.key] = finalChild?.output !== undefined ? resolveOutput(finalChild.output, nextState.context, event, actorScope.self, stateInputMap[finalChild.id]) : undefined;
          }
          internalQueue.push(createDoneStateEvent(ancestorMarker.id, regionOutput));
          rootCompletionNode = ancestorMarker;
          ancestorMarker = ancestorMarker.parent;
        }
        if (ancestorMarker) {
          continue;
        }
        nextState = cloneMachineSnapshot(nextState, {
          status: 'done',
          output: getMachineOutput(rootCompletionNode)
        });
      }
      if (stateInputsChanged) {
        nextState = cloneMachineSnapshot(nextState, {
          _stateInputs: stateInputMap
        });
      }
    };

    // Execute transition content
    const [resolvedTransitionState, transitionExecutableEffects] = resolveActionsWithContext(nextState, event, actorScope, transitionActions);
    nextState = resolvedTransitionState;
    executableActions.push(...transitionExecutableEffects);
    if (context && context !== currentSnapshot.context) {
      nextState = cloneMachineSnapshot(nextState, {
        context
      });
    }
    const transitionContent = nextState.machine._microstepHooks?.transitionContent?.(filteredTransitions, [...mutStateNodeSet]);
    if (transitionContent) {
      const source = filteredTransitions[0].source;
      const [actions, nextContext, raisedEvents, nextChildren] = getStateActionsAndContext(transitionContent, nextState.context, nextState.children, getStateInput(nextState, source.id), 'transition', source);
      if (raisedEvents?.length) {
        internalQueue.push(...raisedEvents);
      }
      if (nextContext || nextChildren) {
        nextState = cloneMachineSnapshot(nextState, {
          ...(nextContext ? {
            context: nextContext
          } : {}),
          ...(nextChildren ? {
            children: nextChildren
          } : {})
        });
      }
      const [resolvedState, effects] = resolveActionsWithContext(nextState, event, actorScope, actions);
      nextState = resolvedState;
      executableActions.push(...effects);
    }

    // Enter states
    if (isInitial || changesState) {
      enterStates();
    }
    const nextStateNodes = [...mutStateNodeSet];
    if (nextState.status === 'done') {
      const allExitActions = [];
      const nextStateNodesToExit = nextStateNodes.sort((a, b) => b.order - a.order);
      nextStateNodesToExit.forEach(stateNode => {
        if (stateNode.exit) {
          const stateInput = getStateInput(nextState, stateNode.id);
          const [exitActions, nextContext, nextInternalEvents, nextChildren] = getStateActionsAndContext(stateNode.exit, nextState.context, nextState.children, stateInput, 'exit', stateNode);
          if (nextContext || nextChildren) {
            nextState = cloneMachineSnapshot(nextState, {
              ...(nextContext ? {
                context: nextContext
              } : {}),
              ...(nextChildren ? {
                children: nextChildren
              } : {})
            });
          }
          allExitActions.push(...exitActions);
          if (nextInternalEvents?.length) {
            internalQueue.push(...nextInternalEvents);
          }
        }
      });
      const [resolvedState, resolvedActions] = resolveActionsWithContext(nextState, event, actorScope, allExitActions);
      nextState = resolvedState;
      executableActions.push(...resolvedActions);
      const [stoppedState, stopEffects] = stopChildren(nextState, event, actorScope);
      nextState = stoppedState;
      executableActions.push(...stopEffects);
      const [withoutTimers, cancelEffects] = cancelTimers(nextState, event, actorScope);
      nextState = withoutTimers;
      executableActions.push(...cancelEffects);
    }
    if (historyValue === currentSnapshot.historyValue && currentSnapshot.nodes.length === mutStateNodeSet.size && currentSnapshot.nodes.every(node => mutStateNodeSet.has(node))) {
      // If context was changed (e.g. by entry actions during self-transition),
      // clone to ensure reference inequality for eventless transition re-evaluation
      if (nextState.context !== originalContext) {
        return [nextState === currentSnapshot ? cloneMachineSnapshot(nextState) : nextState, executableActions, resolvedTransitions];
      }
      return [nextState, executableActions, resolvedTransitions];
    }
    return [cloneMachineSnapshot(nextState, {
      _nodes: nextStateNodes,
      historyValue
    }), executableActions, resolvedTransitions];
  }
}

/**
 * Gets the transition result for a given transition without executing the
 * transition.
 */
function getTransitionResult(transition, snapshot, event, actorScope, options) {
  let transitionArgs;
  const getTransitionArgs = () => transitionArgs ??= isLazyActorScope(actorScope) ? withActorScope({
    context: snapshot.context,
    event,
    output: getEventOutput(event),
    value: snapshot.value,
    children: snapshot.children,
    actions: snapshot.machine.sources.actions,
    actors: snapshot.machine.sources.actors,
    guards: snapshot.machine.sources.guards,
    delays: snapshot.machine.sources.delays,
    reject,
    input: getStateInput(snapshot, transition.source.id)
  }, actorScope) : {
    context: snapshot.context,
    event,
    output: getEventOutput(event),
    value: snapshot.value,
    children: snapshot.children,
    system: actorScope.system,
    parent: actorScope.self._parent,
    self: actorScope.self,
    actions: snapshot.machine.sources.actions,
    actors: snapshot.machine.sources.actors,
    guards: snapshot.machine.sources.guards,
    delays: snapshot.machine.sources.delays,
    reject,
    input: getStateInput(snapshot, transition.source.id)
  };
  if (transition.to) {
    const actions = [];
    const internalEvents = [];
    let attemptedRefProducingEffect = false;
    let res;
    if (options?.selectionResult?.reusable && (options.resolveActions === false || options.selectionResult.operations.length === 0)) {
      res = options.selectionResult.result;
    } else {
      const enqueue = createTransitionEnqueue(actorScope, actions, internalEvents, {
        registeredActors: snapshot.machine.sources.actors,
        actorSubscriptions: true,
        createActors: options?.resolveActions ?? true,
        onRefProducingCall: () => {
          attemptedRefProducingEffect = true;
        }
      });
      const speculativeSelection = options?.resolveActions === false ? beginTransitionSelection(getActorScopeParent(actorScope), 'suppress') : undefined;
      try {
        if (options?.selectionResult?.reusable) {
          res = options.selectionResult.result;
          for (const operation of options.selectionResult.operations) {
            operation(enqueue);
          }
        } else {
          res = transition.to(getTransitionArgs(), enqueue);
          assertSyncTransitionResult(res, event, transition.source.id);
        }
      } finally {
        speculativeSelection?.close();
        closeTransitionEnqueue(enqueue);
      }
    }
    if (isRejection(res)) {
      assertRejectionResult(res, snapshot.machine.schemas?.rejections);
      if (actions.length || internalEvents.length || attemptedRefProducingEffect) {
        throw new Error('A rejecting transition cannot enqueue effects. Check rejection conditions before calling enq.');
      }
      return {
        targets: undefined,
        context: undefined,
        actions: undefined,
        internalEvents: undefined,
        input: undefined
      };
    }
    const targets = res?.target ? resolveTarget(transition.source, toArray(res.target)) : undefined;
    const resolvedInput = res?.input ?? (typeof transition.input === 'function' ? transition.input({
      context: snapshot.context,
      event,
      output: getEventOutput(event)
    }) : transition.input);
    return {
      targets: targets,
      context: res?.context,
      reenter: res?.reenter,
      actions,
      internalEvents,
      input: resolvedInput
    };
  }

  // Resolve input for regular transitions
  const resolvedInput = typeof transition.input === 'function' ? transition.input({
    context: snapshot.context,
    event,
    output: getEventOutput(event)
  }) : transition.input;
  const resolvedContext = typeof transition.context === 'function' ? transition.context(getTransitionArgs()) : transition.context;
  return {
    targets: transition.target,
    context: resolvedContext,
    reenter: transition.reenter,
    actions: undefined,
    internalEvents: undefined,
    input: resolvedInput
  };
}

/**
 * Microsteps one macrostep may take before development builds warn, when the
 * machine sets no `maxIterations` bound.
 */
const LONG_MACROSTEP_WARNING = 1000;

/** Machines that already logged the long-macrostep warning. */
const warnedLongMacrostep = new WeakSet();

/**
 * Thrown when one macrostep takes more microsteps than the machine's
 * `options.maxIterations` (unbounded by default) without reaching a stable state,
 * usually because eventless transitions or raised events form a cycle.
 *
 * @public
 */
class InfiniteTransitionError extends Error {
  constructor(actorId, event, maxIterations, states) {
    super(`Infinite loop detected in actor "${actorId}" processing event "${event.type}": more than ${maxIterations} microsteps without reaching a stable state. Last states: ${states.map(value => JSON.stringify(value)).join(' -> ')}. Check for a cycle of eventless transitions or raised events, or raise the bound with createMachine({ options: { maxIterations } }).` );
    /** The id of the actor that was transitioning, if any. */
    this.actorId = void 0;
    /** The event being processed. */
    this.event = void 0;
    /** The microstep bound that was exceeded. */
    this.maxIterations = void 0;
    /** The last (up to 5) state values visited, oldest first. */
    this.states = void 0;
    this.name = 'InfiniteTransitionError';
    this.actorId = actorId;
    this.event = event;
    this.maxIterations = maxIterations;
    this.states = states.slice();
  }
}
function macrostep(snapshot, event, actorScope, internalQueue, initialMicrosteps = []) {
  // A done, error or stopped snapshot processes no events, as in an actor:
  // every event is unhandled. The initial macrostep passes `initialMicrosteps`
  // and may start from a snapshot that is already done.
  if (snapshot.status !== 'active' && !initialMicrosteps.length) {
    return {
      snapshot,
      microsteps: [[snapshot, [], []]]
    };
  }
  let nextSnapshot = snapshot;
  const microsteps = initialMicrosteps.slice();
  // Whether a transition handled the external event. A handled event always
  // yields a new snapshot object, so `result[0] === snapshot` (with no
  // effects) identifies an unhandled event.
  let handled = false;
  function removeTerminatedChild(terminalEvent) {
    if (terminalEvent.type !== 'xstate.done.actor' && terminalEvent.type !== 'xstate.error.actor') {
      return;
    }
    const {
      actorId,
      sessionId
    } = terminalEvent;
    if (!actorId) {
      return;
    }
    const child = nextSnapshot.children[actorId];
    if (!child) {
      return;
    }
    // The same staleness rule matchesActorSession applies to transition
    // selection: a completion from a different incarnation must not remove
    // the still-running child either.
    if (child.sessionId !== undefined && child.sessionId !== sessionId) {
      return;
    }
    const children = {
      ...nextSnapshot.children
    };
    delete children[actorId];
    actorScope.system._unregister(child);
    nextSnapshot = cloneMachineSnapshot(nextSnapshot, {
      children
    });
    if (microsteps.length) {
      const [, lastEffects, lastTransitions] = microsteps.at(-1);
      microsteps[microsteps.length - 1] = [nextSnapshot, lastEffects, lastTransitions];
    } else {
      microsteps.push([nextSnapshot, [], []]);
    }
  }
  function completeMacrostep() {
    if (handled && nextSnapshot === snapshot) {
      nextSnapshot = cloneMachineSnapshot(snapshot, {});
      if (microsteps.at(-1)?.[0] === snapshot) {
        const [, lastEffects, lastTransitions] = microsteps.at(-1);
        microsteps[microsteps.length - 1] = [nextSnapshot, lastEffects, lastTransitions];
      }
    }
    const effects = microsteps.flatMap(([, actions]) => actions);
    const starts = deriveDeferredStarts(effects);
    const shouldTerminate = (snapshot.status === 'active' || initialMicrosteps.length > 0) && (nextSnapshot.status === 'done' || nextSnapshot.status === 'error');
    if (starts.length || shouldTerminate) {
      const terminalEffects = shouldTerminate ? [...starts, createTerminationEffect(actorScope, nextSnapshot)] : starts;
      if (microsteps.length) {
        const [lastSnapshot, lastEffects, lastTransitions] = microsteps.at(-1);
        microsteps[microsteps.length - 1] = [lastSnapshot, [...lastEffects, ...terminalEffects], lastTransitions];
      } else {
        microsteps.push([nextSnapshot, terminalEffects, []]);
      }
    }
    completeSpawnAllocation(actorScope);
    return {
      snapshot: nextSnapshot,
      microsteps
    };
  }
  function addMicrostep(step, transitions) {
    transitions = step[2] ?? transitions;
    // collect microsteps; their transitions are surfaced on the enclosing
    // '@xstate.transition' event via its `microsteps[]` facet (there is no
    // standalone microstep event) and returned by `getMicrosteps()`
    if (!isInertActorScope(actorScope) && (event.type === XSTATE_INIT || (actorScope.system._hasInspectionObservers?.() ?? true))) {
      const collectedMicrosteps = actorScope.self._collectedMicrosteps || [];
      collectedMicrosteps.push(...transitions);
      actorScope.self._collectedMicrosteps = collectedMicrosteps;
    }
    microsteps.push([step[0], step[1], transitions]);
  }

  // Handle stop event
  if (event.type === XSTATE_STOP) {
    const [stoppedChildrenSnapshot, stopEffects] = stopChildren(nextSnapshot, event, actorScope);
    const [withoutTimers, cancelEffects] = cancelTimers(stoppedChildrenSnapshot, event, actorScope);
    nextSnapshot = cloneMachineSnapshot(withoutTimers, {
      status: 'stopped'
    });
    addMicrostep([nextSnapshot, [...stopEffects, ...cancelEffects]], []);
    return completeMacrostep();
  }
  let nextEvent = event;
  if (event.type === XSTATE_TIMER) {
    const key = readTimerKey(event);
    const index = key ? nextSnapshot.timers.findIndex(timer => matchesTimerKey(timer, key) && (!('occurrence' in event) || timer.occurrence === event.occurrence)) : -1;
    if (index === -1) {
      return completeMacrostep();
    }
    const timer = nextSnapshot.timers[index];
    const timers = nextSnapshot.timers.filter((_, i) => i !== index);
    nextSnapshot = cloneMachineSnapshot(nextSnapshot, {
      timers
    });
    if (timer.type === '@xstate.raise') {
      internalQueue.push(timer.event);
      addMicrostep([nextSnapshot, []], []);
    } else {
      const target = timer.target === 'self' ? actorScope.self : timer.target;
      addMicrostep([nextSnapshot, [createSendToEffect(actorScope, target, timer.event)]], []);
    }
  }

  // Assume the state is at rest (no raised events)
  // Determine the next state based on the next microstep
  if (nextEvent.type !== XSTATE_INIT && nextEvent.type !== XSTATE_TIMER) {
    const currentEvent = nextEvent;
    const isErr = isErrorEvent(currentEvent);
    const selectionResults = new Map();
    const transitions = nextSnapshot.machine.getTransitionData(nextSnapshot, currentEvent, actorScope, selectionResults);
    const rejected = [...selectionResults.values()].some(result => isRejection(result.result));
    if (isErr && !transitions.length && !rejected) {
      if (currentEvent.type === 'xstate.error.actor' && !matchesActorSession(currentEvent, nextSnapshot, currentEvent.actorId)) {
        return completeMacrostep();
      }
      // TODO: we should likely only allow transitions selected by very explicit descriptors
      // `*` shouldn't be matched, likely `xstate.error.*` shouldn't be either
      nextSnapshot = cloneMachineSnapshot(snapshot, {
        status: 'error',
        error: currentEvent.error
      });
      addMicrostep([nextSnapshot, []], []);
      removeTerminatedChild(currentEvent);
      return completeMacrostep();
    }
    handled = transitions.length > 0 || rejected;
    const step = microstep(transitions, snapshot, actorScope, nextEvent, false,
    // isInitial
    internalQueue, selectionResults);
    nextSnapshot = step[0];
    addMicrostep(step, transitions);
    removeTerminatedChild(currentEvent);
  }
  if (!internalQueue.length && snapshot.machine._hasEventlessTransitions === false) {
    return completeMacrostep();
  }

  // A timer notification must not run eventless transitions before delivery.
  let shouldSelectEventlessTransitions = event.type !== XSTATE_TIMER;
  const maxIterations = snapshot.machine.options?.maxIterations ?? Infinity;
  let iterationCount = 0;
  // The last few state values visited, for the infinite-loop error.
  const recentStates = [];
  while (nextSnapshot.status === 'active') {
    iterationCount++;
    if (iterationCount > maxIterations) {
      throw new InfiniteTransitionError(actorScope.self?.id, event, maxIterations, recentStates);
    }
    if (iterationCount === LONG_MACROSTEP_WARNING + 1 && maxIterations === Infinity && !warnedLongMacrostep.has(snapshot.machine)) {
      warnedLongMacrostep.add(snapshot.machine);
      console.warn(`Actor "${actorScope.self?.id}" took more than ${LONG_MACROSTEP_WARNING} microsteps processing event "${event.type}" without reaching a stable state. Last states: ${recentStates.map(value => JSON.stringify(value)).join(' -> ')}. Check for a cycle of eventless transitions or raised events. To stop a runaway macrostep with an InfiniteTransitionError, set createMachine({ options: { maxIterations } }).`);
    }
    recentStates.push(nextSnapshot.value);
    if (recentStates.length > 5) {
      recentStates.shift();
    }
    let selectionResults;
    let enabledTransitions = [];
    if (shouldSelectEventlessTransitions) {
      // Share the selection evaluations with `microstep`, as the event
      // transition branch does, so a taken eventless transition function is
      // not evaluated again when its result is applied.
      selectionResults = new Map();
      enabledTransitions = selectEventlessTransitions(nextSnapshot, nextEvent, actorScope, selectionResults);
    }

    // eventless transitions should always be selected after selecting *regular* transitions
    // by assigning `undefined` to `previousState` we ensure that `shouldSelectEventlessTransitions` gets always computed to true in such a case
    const previousState = enabledTransitions.length ? nextSnapshot : undefined;
    // Failed eventless guards can raise events even when no transition wins.
    const raisedEvents = nextSnapshot.machine._microstepHooks?.drain(actorScope.self);
    if (raisedEvents?.length) {
      internalQueue.push(...raisedEvents);
    }
    if (!enabledTransitions.length) {
      if (!internalQueue.length) {
        break;
      }
      nextEvent = internalQueue.shift();
      selectionResults = new Map();
      enabledTransitions = nextSnapshot.machine.getTransitionData(nextSnapshot, nextEvent, actorScope, selectionResults);
    }
    const step = microstep(enabledTransitions, nextSnapshot, actorScope, nextEvent, false, internalQueue, selectionResults);
    nextSnapshot = step[0];
    shouldSelectEventlessTransitions = nextSnapshot !== previousState;
    addMicrostep(step, enabledTransitions);
    removeTerminatedChild(nextEvent);
  }
  return completeMacrostep();
}

/**
 * Resolves a partial state value with its full representation in the state
 * node's machine.
 *
 * @param stateValue The partial state value to resolve.
 */
function resolveStateValue(rootNode, stateValue) {
  const allStateNodes = getAllStateNodes(getStateNodes(rootNode, stateValue));
  return getStateValue(rootNode, allStateNodes);
}
function hasEffect(transition, context, event, snapshot, actorScope) {
  if (transition.to) {
    return evaluateTransitionFunction(transition.to, context, event, snapshot, actorScope, snapshot.machine.sources, transition.source.id).enabled;
  }
  return false;
}

/**
 * Throws when a transition, entry, or exit function returned a promise. The promise's
 * rejection is observed so it is never reported as unhandled.
 */
function assertSyncTransitionResult(res, event, sourceId, kind) {
  if (res && typeof res.then === 'function') {
    void Promise.resolve(res).catch(() => {});
    throw new Error(kind && kind !== 'transition' ? `${kind === 'entry' ? 'Entry' : 'Exit'} functions must be synchronous. The ${kind} function of state "${sourceId}" returned a promise (event "${event.type}"). Move async work into an invoked or spawned actor, or enq.effect.` : `Transition functions must be synchronous. Transition for event "${event.type}" in state "${sourceId}" returned a promise. Move async work into an invoked or spawned actor, or enq.effect.`);
  }
}
function createTransitionSelection(parent) {
  const selection = beginTransitionSelection(parent);
  const {
    frame
  } = selection;
  const operations = [];
  let closed = false;
  const record = operation => {
    if (closed) {
      return lateEnqueueCall();
    }
    operations.push(operation);
  };
  const abortRefProducingCall = () => {
    if (closed) {
      return lateEnqueueCall();
    }
    frame.requiresReevaluation = true;
    throw transitionEffectSignal;
  };
  const enqueue = createEnqueueObject({
    cancel: (...args) => record(enq => enq.cancel(...args)),
    emit: (...args) => record(enq => enq.emit(...args)),
    log: (...args) => record(enq => enq.log(...args)),
    raise: (event, options) => {
      if (closed) {
        return lateEnqueueCall();
      }
      assertRaiseEvent(event);
      record(enq => enq.raise(event, options));
    },
    sendTo: (...args) => record(enq => enq.sendTo(...args)),
    stop: (...args) => record(enq => enq.stop(...args)),
    spawn: abortRefProducingCall,
    listen: abortRefProducingCall,
    subscribeTo: abortRefProducingCall
  }, (...args) => record(enq => enq(...args)));
  return {
    frame,
    enqueue,
    operations,
    close() {
      closed = true;
      selection.close();
    }
  };
}
function evaluateTransitionFunction(transitionTo, context, event, snapshot, actorScope, sources, sourceId) {
  let res;
  const selection = createTransitionSelection(getActorScopeParent(actorScope));
  try {
    res = transitionTo(withActorScope({
      context,
      event,
      output: getEventOutput(event),
      value: snapshot.value,
      children: snapshot.children,
      actions: sources.actions,
      actors: sources.actors,
      guards: sources.guards,
      delays: sources.delays,
      reject,
      input: getStateInput(snapshot, sourceId)
    }, actorScope), selection.enqueue);
  } catch (err) {
    if (err === transitionEffectSignal) {
      return {
        enabled: true,
        result: undefined,
        reusable: false
      };
    }
    throw err;
  } finally {
    selection.close();
  }
  assertSyncTransitionResult(res, event, sourceId);
  if (isRejection(res)) {
    assertRejectionResult(res, snapshot.machine.schemas?.rejections);
    if (selection.operations.length || selection.frame.requiresReevaluation) {
      throw new Error('A rejecting transition cannot enqueue effects. Check rejection conditions before calling enq.');
    }
  }
  if (selection.frame.requiresReevaluation) {
    return {
      enabled: true,
      result: undefined,
      reusable: false
    };
  }
  return {
    enabled: res !== undefined || selection.operations.length > 0,
    result: res,
    reusable: true,
    operations: selection.operations
  };
}
function stopChildren(snapshot, event, actorScope) {
  let children;
  if (!snapshot.children || (children = Object.values(snapshot.children).filter(Boolean)).length === 0) {
    return [snapshot, []];
  }
  const actions = [];
  const enqueue = createTransitionEnqueue(actorScope, actions, []);
  for (const child of children) {
    enqueue.stop(child);
  }
  return resolveActionsWithContext(snapshot, event, actorScope, actions);
}
function cancelTimers(snapshot, event, actorScope) {
  if (!snapshot.timers.length) {
    return [snapshot, []];
  }
  const actions = [];
  const enqueue = createTransitionEnqueue(actorScope, actions, []);
  for (const timer of snapshot.timers) {
    enqueue.cancel(getTimerKey(timer));
  }
  return resolveActionsWithContext(snapshot, event, actorScope, actions);
}
function selectEventlessTransitions(snapshot, event, actorScope, selectionResults) {
  snapshot.machine._microstepHooks?.begin(actorScope.self);
  selectionResults ??= new Map();
  const enabledTransitionSet = new Set();
  const atomicStates = snapshot.nodes.filter(isAtomicStateNode).sort((a, b) => a.order - b.order);
  for (const atomicStateNode of atomicStates) {
    loop: for (let stateNode = atomicStateNode; stateNode; stateNode = stateNode.parent) {
      if (!stateNode.always) {
        continue;
      }
      for (const transition of stateNode.always) {
        if (evaluateCandidate(transition, event, snapshot, stateNode, actorScope, selectionResults)) {
          const result = selectionResults?.get(transition);
          if (!isRejection(result?.result)) enabledTransitionSet.add(transition);
          break loop;
        }
      }
    }
  }
  return removeConflictingTransitions(Array.from(enabledTransitionSet), new Set(snapshot.nodes), snapshot, createTransitionResultResolver(snapshot, event, actorScope, false, selectionResults));
}
function evaluateCandidate(candidate, event, snapshot, stateNode, actorScope, selectionResults) {
  if (candidate.matches && !matchesEvent(event, candidate.matches)) {
    return false;
  }
  if (candidate._eventMatcher && !candidate._eventMatcher(event, snapshot)) {
    return false;
  }
  if (candidate.guard) {
    const guardArgs = withActorSelfAndParent({
      context: snapshot.context,
      event,
      output: getEventOutput(event),
      children: snapshot.children,
      actions: stateNode.machine.sources.actions,
      actors: stateNode.machine.sources.actors,
      guards: stateNode.machine.sources.guards,
      delays: stateNode.machine.sources.delays,
      _snapshot: snapshot
    }, actorScope);
    if (!candidate.guard(guardArgs)) {
      return false;
    }
  }
  if (candidate.to) {
    const cachedEvaluation = selectionResults?.get(candidate);
    if (cachedEvaluation) {
      // A shared ancestor is visited once per parallel leaf; reuse the first
      // evaluation so a later one can't overwrite it in `selectionResults`.
      return cachedEvaluation.enabled;
    }
    const evaluation = evaluateTransitionFunction(candidate.to, snapshot.context, event, snapshot, actorScope, stateNode.machine.sources, candidate.source.id);
    selectionResults?.set(candidate, evaluation);
    return evaluation.enabled;
  }
  return true;
}

/**
 * Returns the path of the first value in `value` that does not survive
 * `JSON.stringify` → `JSON.parse` (functions, symbols, bigints, non-finite
 * numbers, Maps, Sets, circular references), or `undefined`. Dates, actor refs
 * and `undefined` properties (omitted by JSON) are skipped.
 */
function findNonJsonPath(value, path) {
  const ancestors = new Set();
  const visit = (current, currentPath) => {
    switch (typeof current) {
      case 'function':
        return {
          path: currentPath,
          kind: 'function'
        };
      case 'symbol':
        return {
          path: currentPath,
          kind: 'symbol'
        };
      case 'bigint':
        return {
          path: currentPath,
          kind: 'bigint'
        };
      case 'number':
        // NaN and ±Infinity serialize as `null`.
        return Number.isFinite(current) ? undefined : {
          path: currentPath,
          kind: String(current)
        };
      case 'object':
        break;
      default:
        return undefined;
    }
    if (current === null || current instanceof Date) {
      return undefined;
    }
    if (current instanceof Map) {
      return {
        path: currentPath,
        kind: 'Map'
      };
    }
    if (current instanceof Set) {
      return {
        path: currentPath,
        kind: 'Set'
      };
    }
    if ('sessionId' in current && 'send' in current && 'ref' in current) {
      // Actor refs persist as `{ "@actor": address }`.
      return undefined;
    }
    if (ancestors.has(current)) {
      return {
        path: currentPath,
        kind: 'circular reference'
      };
    }
    ancestors.add(current);
    for (const key of Object.keys(current)) {
      const found = visit(current[key], Array.isArray(current) ? `${currentPath}[${key}]` : `${currentPath}.${key}`);
      if (found) {
        return found;
      }
    }
    ancestors.delete(current);
    return undefined;
  };
  return visit(value, path);
}

const emptySnapshotRecord = Object.freeze({});
const emptyTimers = Object.freeze([]);
function compactTimers(timers) {
  return timers?.length ? timers : emptyTimers;
}

/**
 * Deep-freezes the plain objects and arrays in machine context so accidental
 * in-place mutation throws instead of silently corrupting state. Actor refs,
 * class instances, Map/Set, Date, etc. are left untouched. Callers guard with
 * `isDevelopment` so production builds pay nothing.
 *
 * @internal
 */
const deepFrozenContext = new WeakSet();
function freezeContext(value, visiting = new Set()) {
  if (!value || typeof value !== 'object' || deepFrozenContext.has(value) || visiting.has(value)) {
    return;
  }
  if (!Array.isArray(value)) {
    const proto = Object.getPrototypeOf(value);
    if (proto !== Object.prototype && proto !== null || isActorRefLike(value)) {
      return;
    }
  }
  visiting.add(value);
  try {
    Object.freeze(value);
  } catch {
    // Some proxies (e.g. framework reactive state) refuse to be frozen.
    return;
  }
  // Descend even if the object was already frozen elsewhere: its children
  // may still be mutable.
  for (const key of Object.keys(value)) {
    freezeContext(value[key], visiting);
  }
  deepFrozenContext.add(value);
}
function compactSnapshotRecord(value) {
  if (value === emptySnapshotRecord) {
    return value;
  }
  return value && Object.keys(value).length ? value : emptySnapshotRecord;
}

/** @public */
function isMachineSnapshot(value) {
  return !!value && typeof value === 'object' && 'machine' in value && 'value' in value;
}

/**
 * The values that `snapshot.matches(...)` accepts for a state value: a state
 * key, a dot-delimited path to a descendant state, or a partial state value.
 * Non-literal state values accept any value.
 */

/**
 * `true` if `TTestStateValue` can match `TStateValue`, checked per position:
 * each literal key names a state at its level and each literal child matches
 * that state. A non-literal value (`string`, or a map with `string` keys)
 * passes at its own position only, so `{ checkout: string }` is accepted and
 * `{ nope: 'payment', checkout: string }` is not.
 */

/**
 * `unknown` if `matches(...)` accepts `TTestStateValue` for `TStateValue`,
 * otherwise `never`. Literal values must name states; a non-literal value
 * (such as a `string` leaf) is accepted at its own position.
 */

/**
 * The `#id` references a snapshot (or union of snapshots) accepts, read from
 * its `getMeta()` keys so the overload does not depend on the state schema.
 */

/** @public */

const machineSnapshotMatches = function matches(testValue) {
  if (typeof testValue === 'string' && isStateId(testValue)) {
    const stateNode = this.machine.getStateNodeById(testValue);
    return this.nodes.includes(stateNode);
  }
  return matchesState(testValue, this.value);
};
const machineSnapshotHasTag = function hasTag(tag) {
  return this.tags.has(tag);
};
const machineSnapshotCan = function can(event) {
  if (!this.machine) {
    console.warn(`state.can(...) used outside of a machine-created State object; this will always return false.`);
  }

  // The dry-run logic lives on the machine so that non-machine bundles
  // (e.g. `createFSM`) don't pay for the transition-resolution machinery.
  return this.machine?._canTransition(this, event) ?? false;
};
const machineSnapshotCheck = function check(event) {
  return this.machine?._checkTransition(this, event) ?? {
    status: 'unhandled'
  };
};
const machineSnapshotToJSON = function toJSON() {
  const {
    nodes,
    _stateInputs,
    _nextTimerId,
    _nextTimerOccurrence,
    _nextActorIds,
    tags,
    machine,
    getMeta,
    getInputs,
    toJSON,
    can,
    check,
    hasTag,
    matches,
    ...jsonValues
  } = this;
  return {
    ...jsonValues,
    tags: Array.from(tags)
  };
};
const machineSnapshotGetMeta = function getMeta() {
  const meta = {};
  for (const stateNode of this.nodes) {
    if (stateNode.meta !== undefined) {
      meta[stateNode.id] = stateNode.meta;
    }
  }
  return meta;
};
const machineSnapshotGetInputs = function getInputs() {
  return this._stateInputs;
};
function collectTags(stateNodes) {
  const tags = new Set();
  for (const stateNode of stateNodes) {
    for (const tag of stateNode.tags) {
      tags.add(tag);
    }
  }
  return tags;
}
function createMachineSnapshot(config, machine, actorRef) {
  const snapshot = {
    status: config.status,
    output: config.output,
    error: config.error,
    machine,
    context: config.context,
    nodes: config._nodes,
    value: config.value ?? getStateValue(machine.root, config._nodes),
    tags: collectTags(config._nodes),
    children: compactSnapshotRecord(config.children),
    timers: compactTimers(config.timers),
    historyValue: compactSnapshotRecord(config.historyValue),
    _stateInputs: compactSnapshotRecord(config._stateInputs),
    _nextTimerId: config._nextTimerId ?? 0,
    _nextTimerOccurrence: config._nextTimerOccurrence ?? 0,
    _nextActorIds: config._nextActorIds,
    matches: machineSnapshotMatches,
    hasTag: machineSnapshotHasTag,
    can: machineSnapshotCan,
    check: machineSnapshotCheck,
    getMeta: machineSnapshotGetMeta,
    getInputs: machineSnapshotGetInputs,
    toJSON: machineSnapshotToJSON
  };
  {
    freezeContext(snapshot.context);
  }
  if (actorRef) {
    setSnapshotActorRef(snapshot, actorRef);
  }
  return snapshot;
}
function cloneMachineSnapshot(snapshot, config = {}) {
  const configWithSnapshot = {
    ...snapshot,
    ...config
  };
  if ((config._nodes ?? snapshot.nodes) === snapshot.nodes) {
    const clonedSnapshot = {
      status: configWithSnapshot.status,
      output: configWithSnapshot.output,
      error: configWithSnapshot.error,
      machine: snapshot.machine,
      context: configWithSnapshot.context,
      nodes: snapshot.nodes,
      value: snapshot.value,
      tags: snapshot.tags,
      children: compactSnapshotRecord(configWithSnapshot.children),
      timers: compactTimers(configWithSnapshot.timers),
      historyValue: compactSnapshotRecord(configWithSnapshot.historyValue),
      _stateInputs: compactSnapshotRecord(configWithSnapshot._stateInputs),
      _nextTimerId: configWithSnapshot._nextTimerId ?? 0,
      _nextTimerOccurrence: configWithSnapshot._nextTimerOccurrence ?? 0,
      _nextActorIds: configWithSnapshot._nextActorIds,
      matches: machineSnapshotMatches,
      hasTag: machineSnapshotHasTag,
      can: machineSnapshotCan,
      check: machineSnapshotCheck,
      getMeta: machineSnapshotGetMeta,
      getInputs: machineSnapshotGetInputs,
      toJSON: machineSnapshotToJSON
    };
    {
      freezeContext(clonedSnapshot.context);
    }
    copySnapshotActorRef(snapshot, clonedSnapshot);
    return clonedSnapshot;
  }
  const clonedSnapshot = createMachineSnapshot({
    ...configWithSnapshot,
    value: undefined
  }, snapshot.machine);
  copySnapshotActorRef(snapshot, clonedSnapshot);
  return clonedSnapshot;
}
function serializeHistoryValue(historyValue) {
  const result = {};
  for (const key in historyValue) {
    const value = historyValue[key];
    if (Array.isArray(value)) {
      result[key] = value.map(item => ({
        id: item.id
      }));
    }
  }
  return result;
}
function getPersistedSnapshot(snapshot, options) {
  const {
    nodes,
    _stateInputs,
    _nextTimerId,
    _nextTimerOccurrence,
    _nextActorIds,
    tags,
    machine,
    children,
    timers,
    context,
    can,
    check,
    hasTag,
    matches,
    getMeta,
    getInputs,
    toJSON,
    ...jsonValues
  } = snapshot;
  {
    // Before persistContext, which rejects cycles with an error.
    warnOnNonJsonPayload({
      context,
      output: jsonValues.output,
      error: jsonValues.error,
      stateInputs: _stateInputs
    }, machine.id);
  }
  const childrenJson = {};
  const timersJson = [];
  const snapshotActor = getSnapshotActorRef(snapshot)?.actor;
  // Invocation identity is needed only when restoring a simulation.
  const persistInvocation = snapshotActor && 'simulate' in snapshotActor && !!snapshotActor.simulate;
  const embedChildren = options?.embedChildren !== false;
  for (const id in children) {
    const child = children[id];
    const sourceKey = typeof child.src === 'string' ? child.src : undefined;
    // An inline invoke has no source key; it restores through the invoke
    // definition with its id among the active states.
    const invoked = sourceKey === undefined && child._invoked === true && nodes.some(node => node.invoke.some(def => def.id === id));
    if (sourceKey === undefined && !invoked && (!options || !('__unsafeAllowInlineActors' in options))) {
      throw new Error('An inline child actor cannot be persisted.' );
    }
    // Children are referenced by their logical address. Embedding the child
    // state is the co-locating runtime's whole-tree checkpoint capability;
    // remote handles never embed — their state lives with another runtime.
    const embed = embedChildren && !isRemoteActorRef(child);
    if (!embed && sourceKey === undefined) {
      // Fail where it is actionable: a by-address reference without a
      // registered source key could be persisted but never restored.
      throw new Error(`Unable to persist child '${id}' by address: it requires a registered source key.` );
    }
    childrenJson[id] = {
      address: child.address,
      // The explicit marker disambiguates a by-address reference from a child
      // whose own persisted snapshot happens to be undefined.
      ...(embed ? {
        snapshot: child.getPersistedSnapshot(options)
      } : {
        remote: true,
        // A remote handle's sessionId IS the host-supplied incarnation
        // token, round-tripped verbatim. A local child persisted by
        // address never stamps its own sessionId: that value is this
        // incarnation's, not a durable identity, and it would make
        // persisted snapshots nondeterministic across replays.
        incarnation: isRemoteActorRef(child) ? child.sessionId : undefined
      }),
      ...(invoked ? {} : {
        src: child.src
      }),
      ...(persistInvocation && embed && !invoked && child._invoked === true ? {
        invoked: true
      } : {}),
      registryKey: child.registryKey,
      syncSnapshot: child._syncSnapshot
    };
  }

  // Only the wall clock is stamped into persisted timers: a custom clock's
  // readings (a simulated clock, a monotonic counter) are meaningless in any
  // other process, and restoring them under the wall clock would fire every
  // pending delay instantly. Pure-transition snapshots have no local
  // schedule; durable executions record an accepted start separately.
  const scheduledTimers = snapshotActor?.system?._clock?.now ? undefined : snapshotActor?.system?._snapshot?._scheduledTimers;
  for (const timer of timers) {
    let event = timer.event;
    if (event.type === 'xstate.timeout.actor') {
      event = {
        ...event
      };
      delete event.sessionId;
    }
    let target;
    if (timer.target === 'self') {
      target = 'self';
    } else if (isSerializedActorRef(timer.target)) {
      // An address-backed target resolves when the timer fires.
      target = {
        ...timer.target
      };
    } else {
      const childId = Object.entries(children).find(([, child]) => child === timer.target)?.[0];
      if (childId) {
        target = childId;
      } else if (timer.target === getSnapshotActorRef(snapshot)?.actor._parent) {
        target = {
          type: 'parent'
        };
      } else {
        throw new Error(`Unable to persist timer ${timer.id !== undefined ? `'${timer.id}'` : `for event '${timer.event.type}'`}: target actor '${timer.target.id}' is no longer addressable from this snapshot.` );
      }
    }
    // A live runtime knows when the timer is due; persist the wall-clock
    // start (dueAt - declared delay) so restore can honor the absolute
    // deadline. Derived from dueAt, not the scheduling moment, so repeated
    // persist/restore cycles keep the same deadline. Without a live schedule
    // (a restored-but-never-started actor, a pure-transition snapshot) the
    // timer's accepted durable start or carried-in start passes through,
    // so re-persisting cannot push the deadline back.
    const scheduled = scheduledTimers?.[getScheduledTimerKey(snapshotActor, getTimerKey(timer))];
    const scheduledAt = scheduled ? scheduled.dueAt - timer.delay : getTimerStart(timer);
    timersJson.push({
      ...(timer.occurrence !== undefined && {
        occurrence: timer.occurrence
      }),
      ...(timer.id !== undefined && {
        id: timer.id
      }),
      ...(timer.seq !== undefined && {
        seq: timer.seq
      }),
      delay: timer.delay,
      type: timer.type,
      event,
      target,
      ...(scheduledAt !== undefined && {
        scheduledAt
      })
    });
  }
  const persisted = {
    ...jsonValues,
    context: persistContext(context, () => getSnapshotActorRef(snapshot)?.actor.id ?? machine.id),
    children: childrenJson,
    timers: timersJson,
    historyValue: serializeHistoryValue(jsonValues.historyValue)
  };
  if (_stateInputs && Object.keys(_stateInputs).length > 0) {
    persisted.stateInputs = _stateInputs;
  }
  // Stores such as Convex reject `_`-prefixed field names.
  persisted.nextTimerId = _nextTimerId;
  if (_nextTimerOccurrence > 0) {
    persisted.nextTimerOccurrence = _nextTimerOccurrence;
  }
  if (_nextActorIds && Object.keys(_nextActorIds).length > 0) {
    persisted.nextActorIds = _nextActorIds;
  }
  if (machine.version !== undefined) {
    persisted.machine = {
      id: machine.id,
      version: machine.version
    };
  }
  return persisted;
}
function warnOnNonJsonPayload(persisted, machineId) {
  for (const key of ['context', 'output', 'error', 'stateInputs']) {
    const found = findNonJsonPath(persisted[key], key);
    if (found) {
      console.warn(`Persisted snapshot of ${describeMachine(machineId)} contains a non-JSON value (${found.kind}) at '${found.path}'. Persisted snapshots must be JSON-serializable; this value will be lost or throw in JSON.stringify.`);
      return;
    }
  }
}
function persistContext(contextPart, getActorId, path = 'context', ancestors = []) {
  // `ancestors` is the current descent path: a shared, non-circular object
  // reached twice is fine; one that contains itself is not JSON.
  ancestors.push(contextPart);
  let copy;
  for (const key in contextPart) {
    const value = contextPart[key];
    if (value && typeof value === 'object') {
      if (isActorRefLike(value)) {
        copy ??= Array.isArray(contextPart) ? contextPart.slice() : {
          ...contextPart
        };
        // The address lets refs to non-children still route after restore.
        copy[key] = {
          '@actor': value.address
        };
      } else {
        const valuePath = Array.isArray(contextPart) ? `${path}[${key}]` : `${path}.${key}`;
        if (ancestors.includes(value)) {
          throw new Error(`Cannot persist actor "${getActorId()}": circular reference at ${valuePath}` );
        }
        const result = persistContext(value, getActorId, valuePath, ancestors);
        if (result !== value) {
          copy ??= Array.isArray(contextPart) ? contextPart.slice() : {
            ...contextPart
          };
          copy[key] = result;
        }
      }
    }
  }
  ancestors.pop();
  return copy ?? contextPart;
}

const symbolObservable = (() => typeof Symbol === 'function' && Symbol.observable || '@@observable')();

function assertValid(validator, request) {
  const error = validator.check(request);
  if (error) {
    throw error;
  }
}

// those are needed to make JSDoc `@link` work properly
// oxlint-disable no-unused-vars

// oxlint-enable no-unused-vars

let executingCustomAction = false;

/** The lifecycle controls enabled by `createActor(logic, { simulate: true })`. @public */

const emptyInspectionRecords = Object.freeze([]);
const reservedMachineEventTypes = {
  'xstate.done.actor': true,
  'xstate.error.actor': true,
  'xstate.error.execution': true,
  'xstate.snapshot.actor': true,
  'xstate.done.state': true,
  'xstate.after': true,
  'xstate.timeout.state': true,
  'xstate.timeout.actor': true,
  [XSTATE_TIMER]: true
};

// those values are currently used by @xstate/react directly so it's important to keep the assigned values in sync
let ProcessingStatus = /*#__PURE__*/function (ProcessingStatus) {
  ProcessingStatus[ProcessingStatus["NotStarted"] = 0] = "NotStarted";
  ProcessingStatus[ProcessingStatus["Running"] = 1] = "Running";
  ProcessingStatus[ProcessingStatus["Stopped"] = 2] = "Stopped";
  return ProcessingStatus;
}({});
const maxNativeTimeout = 2_147_483_647;
class LongTimeout {
  constructor(callback, delay) {
    this.timer = void 0;
    const deadline = performance.now() + delay;
    const tick = () => {
      const remaining = deadline - performance.now();
      if (remaining <= 0) {
        callback();
        return;
      }
      this.timer = setTimeout(tick, Math.min(maxNativeTimeout, Math.ceil(remaining)));
    };
    this.timer = setTimeout(tick, maxNativeTimeout);
  }
  cancel() {
    clearTimeout(this.timer);
  }
}
const defaultClock = {
  setTimeout(callback, delay) {
    return Number.isFinite(delay) && delay > maxNativeTimeout ? new LongTimeout(callback, delay) : setTimeout(callback, delay);
  },
  clearTimeout(timer) {
    if (timer instanceof LongTimeout) {
      timer.cancel();
    } else {
      clearTimeout(timer);
    }
  }
};
const defaultOptions = Object.freeze({
  clock: defaultClock,
  logger: console.log.bind(console)
});
function safeCall(fn, arg) {
  try {
    fn?.(arg);
  } catch (err) {
    reportUnhandledError(err);
  }
}
function executeExecutableEffects(effects, actorScope) {
  if (!effects?.length) {
    return;
  }
  for (const effect of effects) {
    actorScope.actionExecutor(effect);
  }
}

/**
 * Options core passes when it creates actors: the public {@link ActorOptions}
 * plus the parent of a child actor. Not exported from the package entry.
 */

function createActorRef(logic, options) {
  return new Actor(logic, options);
}

/** @internal Completes an invoke reference reserved before parent entry. */
function initializeActorRef(actor, input) {
  actor._initialize(input);
}

/** @internal Releases actors whose creation effects were discarded. */
function discardActorRef(actor) {
  actor._discard();
}

/**
 * An Actor is a running process that can receive events, send events and change
 * its behavior based on the events it receives, which can cause effects outside
 * of the actor. When you run a state machine, it becomes an actor.
 *
 * An `Actor` is the concrete runtime instance with lifecycle methods and
 * system-owned internals. It also satisfies the narrower `ActorRef` contract,
 * so consumer APIs should accept `ActorRef` when they only need to send events
 * or read snapshots.
 *
 * @public
 */
class Actor {
  /**
   * The deterministic logical address of this actor within its system: the
   * `/`-joined path of actor ids from the root. Stable across persistence and
   * restore, unlike `sessionId`, which identifies one incarnation.
   *
   * `/` separates segments, so an id containing one (a state name with a
   * slash reaches its invoked child's id) is percent-encoded to keep the
   * path unambiguous.
   */
  get address() {
    // `id` and `_parent` never change after construction, so the whole chain
    // memoizes to O(1) amortized.
    return this._address ??= this._parent ? `${this._parent.address}/${encodeAddressSegment(this.id)}` : encodeAddressSegment(this.id);
  }

  /** The system to which this actor belongs. */

  get trigger() {
    return this._trigger ??= new Proxy({}, {
      get: (_, eventType) => {
        return payload => {
          this.send({
            ...payload,
            type: eventType
          });
        };
      }
    });
  }
  get send() {
    return this._boundSend ??= this._sendPublic.bind(this);
  }
  /**
   * Creates a new actor instance for the given logic with the provided options,
   * if any.
   *
   * @param logic The logic to create an actor from
   * @param options Actor options
   */
  constructor(logic, options) {
    this.logic = logic;
    /** The current internal state of the actor. */
    this._snapshot = void 0;
    /**
     * The clock that is responsible for setting and clearing timeouts, such as
     * delayed events and transitions.
     */
    this.clock = void 0;
    this.options = void 0;
    /** The unique identifier for this actor relative to its parent. */
    this.id = void 0;
    this._boundProcess = void 0;
    this.mailbox = void 0;
    this._processingMailbox = void 0;
    this._mailboxStarted = false;
    this.observers = void 0;
    /** Whether a consumer subscribed to this actor's error after it errored. */
    this._errorObserved = false;
    this.eventListeners = void 0;
    this.logger = void 0;
    /** @internal */
    this._processingStatus = ProcessingStatus.NotStarted;
    this._forceDeferredActions = false;
    // Actor Ref
    this._parent = void 0;
    /** @internal */
    this._syncSnapshot = void 0;
    this.ref = void 0;
    // TODO: add typings for system
    this._actorScope = void 0;
    /** @internal */
    this._lastSourceRef = void 0;
    /** @internal */
    this._collectedMicrosteps = void 0;
    /** @internal Actions executed during the in-flight transition. */
    this._collectedActions = void 0;
    /** @internal Events relayed to other actors during the in-flight transition. */
    this._collectedSent = void 0;
    /**
     * @internal Whether a transition is in flight: while the actor starts,
     * processes an event, or recovers from an execution error. Sends are recorded
     * for `sent[]` only then.
     */
    this._inTransition = false;
    this._initialEffects = void 0;
    this.registryKey = void 0;
    /** The globally unique process ID for this invocation. */
    this.sessionId = void 0;
    this._address = void 0;
    this.system = void 0;
    /** Lifecycle controls available when the actor was created with `simulate: true`. */
    this.simulate = void 0;
    this._trigger = void 0;
    this._boundSend = void 0;
    this.src = void 0;
    // array of functions to defer
    this._deferred = void 0;
    this._restored = false;
    this._warnedUnhandledTypes = void 0;
    const resolvedOptions = options ? {
      ...defaultOptions,
      ...options
    } : defaultOptions;
    const {
      clock,
      logger,
      parent,
      syncSnapshot,
      id,
      registryKey,
      inspect
    } = resolvedOptions;
    this.system = parent ? parent.system : resolvedOptions._systemRef?.current ?? createRuntimeSystem(this, {
      clock,
      logger,
      createActorRef,
      initializeActorRef,
      discardActorRef
    });
    if (!parent && resolvedOptions._systemRef && !resolvedOptions._systemRef.current) {
      resolvedOptions._systemRef.current = this.system;
      resolvedOptions._systemRef.initialize?.();
    }
    if (inspect && !parent) {
      // Always inspect at the system-level
      this.system.inspect(toObserver(inspect));
    }
    if (resolvedOptions.onRejectedEvent && !parent) {
      this.system.onRejectedEvent(resolvedOptions.onRejectedEvent);
    }
    this.sessionId = resolvedOptions._sessionId ?? bookSessionId(this.system);
    this.id = resolveActorId(this.system, id, {
      parent,
      src: resolvedOptions.src ?? logic
    });
    this.logger = options?.logger ?? this.system._logger;
    this.clock = options?.clock ?? this.system._clock;
    this._parent = parent;
    this._syncSnapshot = syncSnapshot;
    this.options = resolvedOptions;
    this.src = resolvedOptions.src ?? logic;
    if (resolvedOptions.simulate === true) {
      this.simulate = {
        childDone: ({
          id,
          output
        }) => this._simulateChildDone(id, output)
      };
    }
    this.ref = this;
    this._actorScope = this;
    if (registryKey) {
      this.registryKey = registryKey;
      this.system._set(registryKey, this);
    }

    // prepare to collect initial microsteps during initialTransition
    this._collectedMicrosteps = undefined;
    if (!resolvedOptions._deferInitialization) {
      this._initialize();
    }
  }

  /** @internal Initializes a reserved invoke reference after parent entry. */
  _initialize(input = this.options.input) {
    if (input !== this.options.input) {
      this.options = {
        ...this.options,
        input
      };
    }
    const options = this.options;
    const registryKey = this.registryKey;
    const restore = options._restore;
    this._restored = restore !== undefined;
    try {
      if (restore) {
        this._setSnapshot(restore.restore(this._actorScope));
      } else if (options?._inert) {
        // Inert actors (createInertActorScope) only anchor a scope for pure
        // transition functions; computing an initial snapshot here would run
        // init-time side effects (context factories, entry) a second time.
      } else {
        this._inTransition = true;
        try {
          const [snapshot, effects] = finalizeTransitionResult(this._actorScope, undefined, this.logic.initialTransition(this.options?.input, this._actorScope));
          this._setSnapshot(snapshot);
          this._initialEffects = effects.length ? effects : undefined;
        } finally {
          this._inTransition = false;
        }
      }
    } catch (err) {
      // Restored logic may keep its snapshot shape on restore failures (e.g.
      // machines). Otherwise we can't get the true
      // `TSnapshot & { status: 'error'; }`, so this is a lie of sorts.
      this._setSnapshot(restore?.error?.(err) ?? {
        status: 'error',
        output: undefined,
        error: err
      });
      // discard any functions deferred during the failed initial snapshot
      // computation so they can't run against an inconsistent actor
      if (this._deferred) {
        this._deferred.length = 0;
      }
    }
    if (registryKey && this._snapshot.status !== 'active') {
      this.system._unregister(this);
    }

    // Announce actor topology: emitted once for every actor (root and every
    // spawned/invoked child) so the actor graph can be drawn before any
    // transitions occur. This is the only place actor identity is announced.
    if (this.system._hasInspectionObservers?.() ?? true) {
      this.system._sendInspectionEvent({
        type: '@xstate.actor',
        actorRef: this,
        parentRef: this._parent,
        id: this.id,
        src: this.src,
        snapshot: this._snapshot
      });
    }
  }
  /** @internal */
  _getLogger() {
    return this.logger;
  }
  get self() {
    return this;
  }
  get defer() {
    const defer = fn => this._defer(fn);
    Object.defineProperty(this, 'defer', {
      value: defer
    });
    return defer;
  }
  get stopChild() {
    const stopChild = child => this._stopChild(child);
    Object.defineProperty(this, 'stopChild', {
      value: stopChild
    });
    return stopChild;
  }
  get emit() {
    const emit = event => publishEmittedEvent(this, event, this.system);
    Object.defineProperty(this, 'emit', {
      value: emit
    });
    return emit;
  }
  get actionExecutor() {
    const actionExecutor = action => this._executeAction(action);
    Object.defineProperty(this, 'actionExecutor', {
      value: actionExecutor
    });
    return actionExecutor;
  }

  /** @internal */
  _isRunning() {
    return this._processingStatus === ProcessingStatus.Running;
  }

  /** @internal */
  _defer(fn) {
    (this._deferred ??= []).push(fn);
  }

  /** @internal */
  _stopChild(child) {
    if (child._parent !== this) {
      throw new Error(`Cannot stop child actor ${child.id} of ${this.id} because it is not a child` );
    }
    child._stop();
  }

  /** @internal */
  _executeAction(action) {
    const exec = () => {
      // Record every executed action for the '@xstate.transition' inspection
      // event's `actions[]` facet (replaces the v5 '@xstate.action' event).
      if (this.system._hasInspectionObservers?.() ?? true) {
        (this._collectedActions ??= []).push({
          type: action.type,
          params: action.params
        });
      }
      const saveExecutingCustomAction = executingCustomAction;
      try {
        executingCustomAction = true;
        const result = action.exec();
        if (result && typeof result.then === 'function') {
          void Promise.resolve(result).catch(err => {
            if (this._processingStatus === ProcessingStatus.Stopped) {
              return;
            }
            this._recoverOrError(err);
          });
        }
      } finally {
        executingCustomAction = saveExecutingCustomAction;
      }
    };
    if (this._processingStatus === ProcessingStatus.Running && !this._forceDeferredActions) {
      exec();
    } else {
      (this._deferred ??= []).push(exec);
    }
  }

  /** Associates each live snapshot with this actor for later pure transitions. */
  _setSnapshot(snapshot) {
    const previousSnapshot = this._snapshot;
    this._snapshot = snapshot;
    setSnapshotActorRef(snapshot, this, this.system, previousSnapshot);
  }
  _setErrorSnapshot(err, snapshot = this._snapshot) {
    this._setSnapshot({
      ...snapshot,
      status: 'error',
      error: err
    });
  }

  /** Recover via the logic's error event if possible; otherwise error out. */
  _recoverOrError(err, snapshot, previousSnapshot) {
    if (this._tryHandleExecutionError(err, snapshot)) {
      return true;
    }
    this._setErrorSnapshot(err);
    this._error(err, previousSnapshot);
    return false;
  }
  _tryHandleExecutionError(err, snapshot = this._snapshot) {
    // Machine logic can recover from execution errors via `onError`
    // transitions; the logic decides (so the actor stays logic-agnostic).
    const errorEvent = this.logic.getExecutionErrorEvent?.(snapshot, err);
    if (!errorEvent) {
      return false;
    }
    const inTransition = this._inTransition;
    this._inTransition = true;
    try {
      const [nextSnapshot, effects] = finalizeTransitionResult(this._actorScope, snapshot, this.logic.transition(snapshot, errorEvent, this._actorScope));
      this._setSnapshot(nextSnapshot);
      executeExecutableEffects(effects, this._actorScope);
      this.update(nextSnapshot, errorEvent);
      return true;
    } catch {
      return false;
    } finally {
      this._inTransition = inTransition;
    }
  }
  _next(snapshot) {
    for (const observer of this.observers ?? emptyInspectionRecords) {
      safeCall(observer.next, snapshot);
    }
  }
  update(snapshot, event) {
    // Update state
    this._setSnapshot(snapshot);

    // Execute deferred effects
    const deferred = this._deferred;
    for (let i = 0; i < (deferred?.length ?? 0); i++) {
      const deferredFn = deferred[i];
      try {
        deferredFn();
      } catch (err) {
        // this error can only be caught when executing *initial* actions
        // it's the only time when we call actions provided by the user through those deferreds
        // when the actor is already running we always execute them synchronously while transitioning
        // no "builtin deferred" should actually throw an error since they are either safe
        // or the control flow is passed through the mailbox and errors should be caught by the `_process` used by the mailbox
        deferred.length = 0;
        if (this._tryHandleExecutionError(err, snapshot)) {
          return;
        }
        this._setErrorSnapshot(err, snapshot);
        this._error(err);
        break;
      }
    }
    if (deferred) {
      deferred.length = 0;
    }
    switch (this._snapshot.status) {
      case 'active':
        this._next(snapshot);
        break;
    }
    this._inspectTransition(this._snapshot, event);
  }

  /** @internal Emits the transition inspection event; used by the pure
   * `transition()` path for snapshots driven outside a live actor. */
  _inspectTransition(snapshot, event) {
    if (this.system._hasInspectionObservers?.() ?? true) {
      this.system._sendInspectionEvent({
        type: '@xstate.transition',
        actorRef: this,
        event,
        sourceRef: this._lastSourceRef,
        targetRef: this,
        snapshot,
        microsteps: this._collectedMicrosteps ?? emptyInspectionRecords,
        actions: this._collectedActions ?? emptyInspectionRecords,
        sent: this._collectedSent ?? emptyInspectionRecords,
        eventType: event.type
      });
    }
    this._collectedMicrosteps = undefined;
    this._collectedActions = undefined;
    this._collectedSent = undefined;
  }
  _flushInitialEffects() {
    if (!this._initialEffects?.length) {
      return true;
    }
    this._forceDeferredActions = true;
    try {
      executeExecutableEffects(this._initialEffects, this._actorScope);
      this._initialEffects = undefined;
      return true;
    } catch (err) {
      this._initialEffects = undefined;
      if (this._deferred) {
        this._deferred.length = 0;
      }
      this._recoverOrError(err);
      return this._snapshot.status === 'active';
    } finally {
      this._forceDeferredActions = false;
    }
  }

  /**
   * Subscribe an observer to an actor’s snapshot values.
   *
   * @remarks
   * The observer will receive the actor’s snapshot value when it is emitted.
   * The observer can be:
   *
   * - A plain function that receives the latest snapshot, or
   * - An observer object whose `.next(snapshot)` method receives the latest
   *   snapshot
   *
   * @example
   *
   * ```ts
   * // Observer as a plain function
   * const subscription = actor.subscribe((snapshot) => {
   *   console.log(snapshot);
   * });
   * ```
   *
   * @example
   *
   * ```ts
   * // Observer as an object
   * const subscription = actor.subscribe({
   *   next(snapshot) {
   *     console.log(snapshot);
   *   },
   *   error(err) {
   *     // ...
   *   },
   *   complete() {
   *     // ...
   *   }
   * });
   * ```
   *
   * The return value of `actor.subscribe(observer)` is a subscription object
   * that has an `.unsubscribe()` method. You can call
   * `subscription.unsubscribe()` to unsubscribe the observer:
   *
   * @example
   *
   * ```ts
   * const subscription = actor.subscribe((snapshot) => {
   *   // ...
   * });
   *
   * // Unsubscribe the observer
   * subscription.unsubscribe();
   * ```
   *
   * When the actor is stopped, all of its observers will automatically be
   * unsubscribed.
   *
   * @param observer - Either a plain function that receives the latest
   *   snapshot, or an observer object whose `.next(snapshot)` method receives
   *   the latest snapshot
   */

  subscribe(nextListenerOrObserver, errorListener, completeListener) {
    const observer = toObserver(nextListenerOrObserver, errorListener, completeListener);
    if (this._processingStatus !== ProcessingStatus.Stopped) {
      (this.observers ??= new Set()).add(observer);
    } else {
      switch (this._snapshot.status) {
        case 'done':
          safeCall(observer.complete);
          break;
        case 'error':
          {
            const err = this._snapshot.error;
            if (observer.error) {
              if (!observer.passive) {
                this._errorObserved = true;
              }
              safeCall(observer.error, err);
            }
            break;
          }
      }
    }
    return {
      unsubscribe: () => {
        this.observers?.delete(observer);
      }
    };
  }
  on(type, handler) {
    let listeners = this.eventListeners?.get(type);
    if (!listeners) {
      listeners = new Set();
      (this.eventListeners ??= new Map()).set(type, listeners);
    }
    listeners.add(handler);
    return {
      unsubscribe: () => {
        listeners.delete(handler);
      }
    };
  }
  select(selector, equalityFn = Object.is) {
    return {
      subscribe: (observerOrFn, errorListener, completeListener) => {
        const observer = toObserver(observerOrFn, errorListener, completeListener);
        let selected = selector(this.getSnapshot());
        return this.subscribe({
          next: snapshot => {
            const next = selector(snapshot);
            if (!equalityFn(selected, next)) {
              selected = next;
              observer.next?.(next);
            }
          },
          error: observer.error,
          complete: observer.complete
        });
      },
      get: () => selector(this.getSnapshot())
    };
  }

  /** Starts the Actor from the initial state */
  start() {
    const inTransition = this._inTransition;
    this._inTransition = true;
    try {
      return this._start();
    } finally {
      this._inTransition = inTransition;
    }
  }
  _start() {
    if (this._processingStatus === ProcessingStatus.Running) {
      // Do not restart the service if it is already started
      return this;
    }
    if (this._processingStatus === ProcessingStatus.Stopped) {
      const status = this._snapshot.status;
      if (status === 'done' || status === 'error') {
        // A terminated actor has nothing left to start.
        return this;
      }
      // Actors are single-use: a stopped actor cannot be restarted.
      throw new Error(`Actor ${this.id} was stopped and cannot be restarted. Create a new actor with createActor().` );
    }
    if (this._syncSnapshot) {
      this.subscribe({
        next: snapshot => {
          if (snapshot.status === 'active') {
            relayChildLifecycleEvent(this, this._parent, {
              type: 'xstate.snapshot.actor',
              actorId: this.id,
              sessionId: this.sessionId,
              snapshot
            });
          }
        },
        error: () => {}
      });
    }
    this.system._register(this.sessionId, this);
    if (this.registryKey) {
      this.system._set(this.registryKey, this);
    }
    this._processingStatus = ProcessingStatus.Running;
    this._lastSourceRef = this._parent;
    const status = this._snapshot.status;
    switch (status) {
      case 'done':
        // a state machine can be "done" upon initialization (it could reach a final state using initial microsteps)
        // we still need to complete observers, flush deferreds etc
        if (this._restored) {
          // Restoration does not replay the transition that originally
          // terminated the actor, and must not notify the parent again.
          this._next(this._snapshot);
          this._stopProcedure();
          this._complete();
          return this;
        }
        if (!this._flushInitialEffects()) {
          return this;
        }
        this.update(this._snapshot, createInitEvent(this.options.input));
        // TODO: rethink cleanup of observers, mailbox, etc
        return this;
      case 'error':
        this._error(this._snapshot.error);
        return this;
      case 'stopped':
        // A restored stopped snapshot is terminal: the actor does not process
        // events or run transitions.
        this._stopProcedure();
        this._complete();
        return this;
    }
    if (!this._parent) {
      this.system.start();
    }
    if (!this._flushInitialEffects()) {
      return this;
    }
    if (this.logic.start) {
      try {
        this.logic.start(this._snapshot, this._actorScope, {
          restored: this._restored
        });
      } catch (err) {
        this._setErrorSnapshot(err);
        this._error(err);
        return this;
      }
    }
    if (!this._restored && !this._deferred?.length && !this.observers?.size && !(this.system._hasInspectionObservers?.() ?? true)) {
      // Starting changes the registered system view associated with the
      // snapshot, even when there is nothing to publish or execute.
      if (!refreshSnapshotActorRefRoot(this._snapshot, this, this.system)) {
        this._setSnapshot(this._snapshot);
      }
      this._collectedMicrosteps = undefined;
      this._collectedActions = undefined;
      this._collectedSent = undefined;
    } else {
      this.update(this._snapshot, createInitEvent(this.options.input));
    }
    if (this._restored) {
      const timers = this._snapshot.timers ?? [];
      // scheduledAt is only persisted from — and only meaningful under — the
      // wall clock; a custom clock (a simulated clock, a monotonic counter)
      // restores every timer with its declared delay. The clamp bounds
      // remaining time by the declared delay in case the wall clock moved
      // backwards between persist and restore.
      const wallClock = !this.system._clock.now;
      const now = Date.now();
      for (const timer of timers) {
        // A timer persisted from a live runtime carries its wall-clock start;
        // honor the absolute deadline instead of restarting the full delay.
        // Without a start (a pure-transition snapshot, or an older snapshot)
        // the declared delay is all there is.
        const delay = wallClock && timer.scheduledAt !== undefined ? Math.min(timer.delay, Math.max(0, timer.scheduledAt + timer.delay - now)) : timer.delay;
        this.system.scheduleTimer(this, {
          ...getTimerKey(timer),
          occurrence: timer.occurrence
        }, delay);
      }
      this._restored = false;
    }
    this._mailboxStarted = true;
    this.mailbox?.start();
    return this;
  }
  _process(item) {
    const inTransition = this._inTransition;
    const processingMailbox = this._processingMailbox;
    this._processingMailbox = this.mailbox;
    this._inTransition = true;
    try {
      this._processEvent(item);
    } finally {
      this._inTransition = inTransition;
      this._processingMailbox = processingMailbox;
    }
  }
  _processEvent({
    event,
    sourceRef,
    simulatedCompletion
  }) {
    this._lastSourceRef = sourceRef;
    const previousSnapshot = this._snapshot;
    let nextState;
    let caughtError;
    try {
      nextState = finalizeTransitionResult(this._actorScope, previousSnapshot, simulatedCompletion ? this._prepareSimulatedCompletion(event, simulatedCompletion.output) : this.logic.transition(previousSnapshot, event, this._actorScope));
    } catch (err) {
      // we wrap it in a box so we can rethrow it later even if falsy value gets caught here
      caughtError = {
        err
      };
    }
    if (caughtError) {
      this._collectedMicrosteps = undefined;
      this._collectedActions = undefined;
      this._collectedSent = undefined;
      if (simulatedCompletion) {
        simulatedCompletion.failure = {
          error: caughtError.err
        };
        return;
      }
      if (!this._recoverOrError(caughtError.err)) {
        this._inspectTransition(this._snapshot, event);
      }
      return;
    }
    if (!nextState) {
      return;
    }
    let snapshot = this._snapshot;
    try {
      const [nextSnapshot, effects] = nextState;
      if (nextSnapshot === previousSnapshot && !effects.length &&
      // State machine snapshots only; other logic may ignore events freely.
      'machine' in previousSnapshot && event.type !== XSTATE_STOP && (!sourceRef || !Object.hasOwn(reservedMachineEventTypes, event.type))) {
        this._reportUnhandledEvent(event);
      }
      snapshot = nextSnapshot;
      this._setSnapshot(snapshot);
      executeExecutableEffects(effects, this._actorScope);
      this.update(snapshot, event);
    } catch (err) {
      if (!this._recoverOrError(err, snapshot, previousSnapshot)) {
        this._inspectTransition(this._snapshot, event);
      }
      return;
    }
    if (event.type === XSTATE_STOP && !simulatedCompletion) {
      this._stopProcedure();
      this._complete();
    }
  }
  _simulateChildDone(id, output) {
    if (protectSelectionRelay(this)) {
      return;
    }
    const snapshot = this.getSnapshot();
    const child = isMachineSnapshot(snapshot) && snapshot.nodes.some(node => node.invoke.some(invoke => invoke.id === id)) ? snapshot.children[id] : undefined;
    if (!this._isRunning() || !(child instanceof Actor) || child._parent !== this || child._invoked !== true || !child._isRunning() || child.getSnapshot().status !== 'active') {
      throw new Error(`Actor "${this.id}" has no active invoked child with id "${id}".` );
    }
    if (!child._mailboxStarted || child._inTransition) {
      throw new Error(`Cannot simulate completion while child actor "${id}" is processing an event.` );
    }
    const completion = {
      output
    };
    child._enqueue({
      event: {
        type: XSTATE_STOP
      },
      sourceRef: undefined,
      simulatedCompletion: completion
    });
    if (completion.failure) {
      throw completion.failure.error;
    }
  }
  _prepareSimulatedCompletion(stopEvent, output) {
    const [stopped, cleanup] = this.logic.transition(this._snapshot, stopEvent, this._actorScope);
    if (stopped.status === 'done' || stopped.status === 'error') {
      return [stopped, cleanup];
    }
    const completionEvent = this.logic[systemLogicMetadata]?.simulationCompletionEvent?.(output);
    if (completionEvent) {
      // Async logic computes the same output and effect record as a real
      // resolution. Its cleanup comes first because the real work is pending.
      this._lastSourceRef = this;
      try {
        const [completed, effects] = this.logic.transition(this._snapshot, completionEvent, this._actorScope);
        if (completed.status !== 'done') {
          throw new Error(isDevelopment ? `Simulated completion did not finish child actor "${this.id}".` : xstateError(79, this.id));
        }
        return [completed, [...cleanup, ...effects]];
      } finally {
        this._lastSourceRef = undefined;
      }
    }
    const completed = {
      ...stopped,
      status: 'done',
      output,
      error: undefined
    };
    if (this.logic.validator) {
      assertValid(this.logic.validator, {
        kind: 'result',
        logic: this.logic,
        snapshot: completed,
        effects: cleanup
      });
    }
    return [completed, cleanup];
  }
  _reportUnhandledEvent(event) {
    if (this.options.onUnhandledEvent) {
      safeCall(() => this.options.onUnhandledEvent?.(event, this._snapshot));
    } else {
      const to = event.type === 'xstate.route' ? ` to ${JSON.stringify(event.to)}` : '';
      const warned = this._warnedUnhandledTypes ??= new Set();
      if (!warned.has(event.type + to)) {
        warned.add(event.type + to);
        console.warn(`Actor ${this.id} received event "${event.type}"${to} in state ${JSON.stringify(this._snapshot.value)} with no matching transition`);
      }
    }
  }

  /** @internal */
  _emit(event) {
    for (const listeners of [this.eventListeners?.get(event.type), this.eventListeners?.get('*')]) {
      if (listeners) {
        for (const handler of listeners) {
          safeCall(handler, event);
        }
      }
    }
  }

  /** @internal */
  _terminate(termination) {
    if (termination.status === 'done') {
      // The terminal snapshot is published before observer completion and the
      // parent notification, matching actor lifecycle order.
      this._next(this._snapshot);
      this._stopProcedure();
      this._complete();
      if (this._parent) {
        relayChildLifecycleEvent(this, this._parent, createDoneActorEvent(this.id, termination.output, this.sessionId));
      }
      return;
    }
    if (termination.status === 'error') {
      this._error(termination.error);
    }
  }

  /** @internal Discards a newly allocated actor without running its effects. */
  _discard() {
    if (this._processingStatus !== ProcessingStatus.NotStarted) {
      return;
    }
    this._stop();
    for (const child of Object.values(this._snapshot?.children ?? {})) {
      if (child?._parent === this) {
        this.system.discardActorRef(child);
      }
    }
    for (const effect of this._initialEffects ?? []) {
      if (isBuiltInExecutableEffect(effect) && effect.type === XSTATE_SPAWN && effect.actor._parent === this) {
        this.system.discardActorRef(effect.actor);
      }
    }
    this._initialEffects = undefined;
    this._deferred = undefined;
  }

  /** @internal */
  _stop() {
    if (this._processingStatus === ProcessingStatus.Stopped) {
      return this;
    }
    this.mailbox?.clear();
    if (this._processingStatus === ProcessingStatus.NotStarted) {
      this._processingStatus = ProcessingStatus.Stopped;
      this.system._unregister(this);
      return this;
    }
    this._send({
      type: XSTATE_STOP
    });
    this.system._unregister(this);
    return this;
  }

  /** Stops the Actor and unsubscribe all listeners. */
  stop() {
    if (this._parent) {
      throw new Error('A non-root actor cannot be stopped directly.' );
    }
    return this._stop();
  }
  _complete() {
    for (const observer of this.observers ?? emptyInspectionRecords) {
      safeCall(observer.complete);
    }
    this.observers?.clear();
    this.eventListeners?.clear();
  }

  /**
   * Reports an unhandled error unless a consumer observes it before the
   * report runs. An actor can error before its creator has a chance to
   * subscribe, so the check waits one macrotask for a subscriber with an
   * `error` callback.
   */
  _reportUnlessObserved(err) {
    setTimeout(() => {
      if (!this._errorObserved) {
        reportUnhandledError(err);
      }
    });
  }
  _error(err, previousSnapshot) {
    this._stopProcedure();
    // Transition calculation or effect execution may fail before child stop
    // effects run. Keep the previous snapshot's children when calculation has
    // already removed them, and include children owned by non-machine logic
    // from the runtime registry.
    const children = new Set();
    for (const snapshot of [this._snapshot, previousSnapshot]) {
      const snapshotChildren = snapshot?.children;
      for (const child of Object.values(snapshotChildren ?? {})) {
        if (child?._parent === this && typeof child.getSnapshot === 'function') {
          children.add(child);
        }
      }
    }
    for (const child of this.system._peekChildren?.()?.values() ?? []) {
      if (child._parent === this) {
        children.add(child);
      }
    }
    for (const child of children) {
      try {
        if (child.getSnapshot().status !== 'active') {
          continue;
        }
        const result = this.system.stopActor(child);
        if (result) {
          void Promise.resolve(result).catch(reportUnhandledError);
        }
      } catch (error) {
        reportUnhandledError(error);
      }
    }
    if (!this.observers?.size) {
      if (!this._parent) {
        this._reportUnlessObserved(err);
      }
    } else {
      let reportError = false;
      let handled = false;
      for (const observer of this.observers) {
        const errorListener = observer.error;
        if (!observer.passive) {
          reportError ||= !errorListener;
          handled ||= !!errorListener;
        }
        safeCall(errorListener, err);
      }
      reportError ||= !handled;
      this.observers.clear();
      if (reportError) {
        this._reportUnlessObserved(err);
      }
    }
    this.eventListeners?.clear();
    if (this._parent) {
      relayChildLifecycleEvent(this, this._parent, createErrorActorEvent(this.id, err, this.sessionId));
    }
  }
  _stopProcedure() {
    if (this._processingStatus !== ProcessingStatus.Running) {
      // Actor already stopped; do nothing
      return;
    }

    // Cancel all delayed events
    this.system.cancelAllTimers(this);

    // TODO: mailbox.reset
    this.mailbox?.clear();
    this.mailbox = undefined;
    this._boundProcess = undefined;
    this._mailboxStarted = false;
    this._processingStatus = ProcessingStatus.Stopped;
    this.system._unregister(this);
  }

  /** @internal */
  _deferDelivery(fn) {
    const mailbox = this._processingMailbox ?? this.mailbox;
    if (mailbox) {
      mailbox.defer(fn);
    } else {
      fn();
    }
  }

  /** @internal */
  _send(event, sourceRef) {
    if (this._processingStatus === ProcessingStatus.Stopped) {
      this.system.deadLetter(sourceRef, this, event, 'stopped');
      return;
    }
    this._enqueue({
      event,
      sourceRef
    });
  }
  _enqueue(item) {
    let mailbox = this.mailbox;
    if (!mailbox) {
      this._boundProcess ??= this._process.bind(this);
      mailbox = this.mailbox = new Mailbox(this._boundProcess);
      if (this._mailboxStarted) {
        mailbox.start();
      }
    }
    mailbox.enqueue(item);
  }

  /**
   * Sends an event to the running Actor to trigger a transition.
   *
   * @param event The event to send
   */
  _sendPublic(event) {
    if (typeof event === 'string') {
      throw new Error(`Only event objects may be sent to actors; use .send({ type: "${event}" }) instead`);
    }
    this.system._relay(undefined, this, event);
  }

  /**
   * Returns the actor's serializable logical identity: `{ "@actor": address }`.
   * The result can be used as an `enq.sendTo(...)` target.
   */
  toJSON() {
    return {
      '@actor': this.address
    };
  }

  /**
   * Obtain the internal state of the actor, which can be persisted.
   *
   * @remarks
   * The internal state can be persisted from any actor, not only machines.
   *
   * Note that the persisted state is not the same as the snapshot from
   * {@link Actor.getSnapshot}. Persisted state represents the internal state of
   * the actor, while snapshots represent the actor's last emitted value.
   *
   * Can be restored with {@link ActorOptions.snapshot}
   * @see https://stately.ai/docs/persistence
   */

  getPersistedSnapshot(options) {
    return this.logic.getPersistedSnapshot(this._snapshot, options);
  }
  [symbolObservable]() {
    return this;
  }

  /**
   * Read an actor’s snapshot synchronously.
   *
   * @remarks
   * The snapshot is the last value the actor published, not a query of its
   * private state: the actor emits a snapshot when it transitions, and this
   * returns that cached last emission. The read is coherent within one
   * synchronous transition turn because event processing runs to completion;
   * across asynchronous boundaries it may be stale, like any observed value.
   *
   * Only co-located actors publish full snapshots. A location-transparent
   * remote handle exposes lifecycle only ({ status, output?, error? }): while
   * the handle exists among its parent's children the child is presumed
   * `active`, and its terminal result arrives as a completion event.
   *
   * Note that some actors, such as callback actors generated with
   * `createCallbackLogic`, will not emit snapshots.
   * @see {@link Actor.subscribe} to subscribe to an actor’s snapshot values.
   * @see {@link Actor.getPersistedSnapshot} to persist the internal state of an actor (which is more than just a snapshot).
   */
  getSnapshot() {
    if (!this._snapshot) {
      throw new Error(`Snapshot can't be read while the actor initializes itself`);
    }
    return this._snapshot;
  }
}

/**
 * `'input'` when creating an actor from `TLogic` requires input (its input type
 * does not accept `undefined`), otherwise `never`.
 *
 * @public
 */

/**
 * The options `createActor` (and framework hooks) require for `TLogic`:
 * `{ input }` when the logic requires input, otherwise nothing.
 *
 * @public
 */

/** Options accepted by {@link createActor}. */

/**
 * Creates a new actor instance for the given actor logic with the provided
 * options, if any.
 *
 * @remarks
 * When you create an actor from actor logic via `createActor(logic)`, you
 * implicitly create an actor system where the created actor is the root actor.
 * Any actors spawned from this root actor and its descendants are part of that
 * actor system.
 * @example
 *
 * ```ts
 * import { createActor } from 'xstate';
 * import { someActorLogic } from './someActorLogic.ts';
 *
 * // Creating the actor, which implicitly creates an actor system with itself as the root actor
 * const actor = createActor(someActorLogic);
 *
 * actor.subscribe((snapshot) => {
 *   console.log(snapshot);
 * });
 *
 * // Actors must be started by calling `actor.start()`, which will also start the actor system.
 * actor.start();
 *
 * // Actors can receive events
 * actor.send({ type: 'someEvent' });
 *
 * // You can stop root actors by calling `actor.stop()`, which will also stop the actor system and all actors in that system.
 * actor.stop();
 * ```
 *
 * @param logic - The actor logic to create an actor from. For a state machine
 *   actor logic creator, see {@link createMachine}. Other actor logic creators
 *   include {@link createCallbackLogic}, {@link createEventObservableLogic},
 *   {@link createObservableLogic}, {@link createStepLogic}, and
 *   {@link createAsyncLogic}.
 * @param options - Actor options
 * @public
 */

function createActor(logic, ...[options]) {
  diagnoseActorOptions(options);
  return new Actor(logic, options);
}

export { XSTATE_INIT as $, matchesTimerKey as A, isMachineSnapshot as B, listenerLogic as C, subscriptionLogic as D, createListenerLogic as E, createSubscriptionLogic as F, Actor as G, matchesState as H, InfiniteTransitionError as I, toObserver as J, executeEffects as K, isBuiltInExecutableEffect as L, deliverEvent as M, runStep as N, stopActor as O, ProcessingStatus as P, terminateActor as Q, createInitEvent as R, assertValid as S, createDeadLetterEffect as T, createCustomEffect as U, XSTATE_LOGIC_EFFECT_START as V, XSTATE_LOGIC_EFFECT_RESOLVE as W, XSTATE_ATTACHED_FORWARD as X, XSTATE_LOGIC_EFFECT_REJECT as Y, createEmitEffect as Z, createSendToEffect as _, assertUnreservedSourceName as a, peekSnapshotActorRef as a$, publishEmittedEvent as a0, resolveRegisteredActorSource as a1, allocateChildId as a2, assertChildIdFree as a3, reserveChildId as a4, hasUnescapedDot as a5, STATE_DELIMITER as a6, mapValues as a7, createInvokeId as a8, getDelayedTransitions as a9, createErrorPlatformEvent as aA, withActorSelf as aB, resolveActionsWithContext as aC, freezeContext as aD, takeSpawnAllocationCounters as aE, mergeActorIdCounters as aF, createSpawnEffect as aG, initialMicrostep as aH, createStartEffect as aI, isStateId as aJ, getPersistedSnapshot as aK, detachedScopes as aL, toStatePath as aM, isAmbientInspectionActive as aN, getProperAncestors as aO, isRemoteActorRef as aP, getAllOwnEvents as aQ, matchesEvent as aR, getInitialStateNodes as aS, getTransitionEntrySet as aT, getRootActorId as aU, RUNTIME_OPERATIONS as aV, createTimerEffect as aW, getSnapshotActorRef as aX, adoptSystem as aY, getInspectionBaseSystem as aZ, withExecutionOwner as a_, getCandidates as aa, evaluateCandidate as ab, formatTransition as ac, NULL_EVENT as ad, toTransitionConfigArray as ae, matchesActorSession as af, describeMachine as ag, isDevelopment as ah, xstateError as ai, formatRouteTransitions as aj, resolveStateValue as ak, isInFinalState as al, createInertActorScope as am, setInertActorScopeSnapshot as an, beginSpawnAllocation as ao, attachSnapshotActorRef as ap, macrostep as aq, isInertActorScope as ar, setSnapshotActorRef as as, cloneMachineSnapshot as at, selectEventTransitions as au, isRejection as av, XSTATE_TIMER as aw, selectNonConflictingTransitions as ax, getTransitionResult as ay, hasEffect as az, getStateNodes as b, getTimerStart as b0, recordTimerStart as b1, reportUnhandledError as b2, withSystemInspector as b3, withExecutionIdentity as b4, diagnoseActorOptions as b5, createRemoteActorRef as b6, createInvokeTimeoutEvent as b7, parseGeneratedActorId as b8, resolveInvokedActorLogic as c, diagnoseAuthorConfig as d, isActorRefLike as e, createMachineSnapshot as f, getAllStateNodes as g, diagnoseSetupConfig as h, isAtomicStateNode as i, createActor as j, encodeAddressSegment as k, getActorIdPrefix as l, matchesEventDescriptor as m, finalizeTransitionResult as n, getTimerKey as o, parseDelayToMilliseconds as p, isSerializedActorRef as q, reject as r, systemLogicMetadata as s, toArray as t, readTimerKey as u, XSTATE_STOP_EFFECT as v, XSTATE_STOP as w, createDoneActorEvent as x, createErrorActorEvent as y, serializeTimerKey as z };
