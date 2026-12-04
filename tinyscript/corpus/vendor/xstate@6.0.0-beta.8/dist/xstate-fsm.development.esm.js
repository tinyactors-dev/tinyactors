export { t as types } from './schema.types-1cd4652e.development.esm.js';

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/**
 * A snapshot of a compact FSM. `status`, `output`, and `error` match the
 * snapshot shape shared by all actor logic, so an FSM can run in
 * `createActor`. An FSM snapshot is always `'active'`.
 *
 * @public
 */

/**
 * The result of an FSM transition: `[nextSnapshot, effects]`. FSMs have no
 * effects, so `effects` is always empty. The tuple matches the
 * `(snapshot, event) => [snapshot, effects]` protocol shared with full XState
 * actor logic.
 *
 * @public
 */

/**
 * Pure logic returned by `createFSM`. It structurally satisfies `ActorLogic`,
 * so it works with `createActor`, `transition`, and `initialTransition` from
 * `xstate`.
 *
 * @public
 */

/** @public */

/** @public */

/** @public */
function setup(_config = {}) {
  return {
    createFSM: config => createFSM(config)
  };
}

/** @public */
function createFSM(config) {
  const createSnapshot = (value, context) => ({
    status: 'active',
    value,
    context,
    output: undefined,
    error: undefined
  });
  const checkTransition = transition => {
    if (typeof transition === 'string') {
      throw new TypeError(`Use { target: ${JSON.stringify(transition)} } instead of a string transition. Run the @xstate/codemod string-targets transform.`);
    }
  };
  let hasAlways = false;
  for (const value of Object.getOwnPropertyNames(config.states)) {
    const state = config.states[value];
    checkTransition(state?.always);
    hasAlways ||= state?.always !== undefined;
    for (const type of Object.getOwnPropertyNames(state?.on ?? {})) {
      checkTransition(state.on[type]);
    }
  }
  const getState = value => Object.hasOwn(config.states, value) ? config.states[value] : undefined;
  const step = (snapshot, selected, event) => {
    const result = typeof selected === 'function' ? selected({
      context: snapshot.context,
      event
    }) : selected;
    checkTransition(result);
    if (!result) {
      return undefined;
    }
    let {
      value,
      context
    } = snapshot;
    const {
      target = value,
      context: patch
    } = result;
    for (const key of Reflect.ownKeys({
      ...patch
    })) {
      if (!Object.hasOwn(context, key) || !Object.is(patch[key], context[key])) {
        context = {
          ...context,
          ...patch
        };
      }
    }
    return target === value && context === snapshot.context ? snapshot : createSnapshot(target, context);
  };
  const settle = (snapshot, event) => {
    for (;;) {
      const next = step(snapshot, getState(snapshot.value)?.always, event);
      if (!next) {
        return snapshot;
      }
      snapshot = next;
    }
  };
  const initialSnapshot = createSnapshot(config.initial, config.context ?? {});
  const initialState = hasAlways ? settle(initialSnapshot, {
    type: 'xstate.init'
  }) : initialSnapshot;
  return {
    id: config.id,
    config,
    initialState,
    initialTransition: () => [initialState, []],
    getInitialSnapshot: () => initialState,
    getPersistedSnapshot: snapshot => snapshot,
    transition(snapshot, event) {
      const transitions = (Object.hasOwn(config.states, snapshot.value) ? config.states[snapshot.value] : undefined)?.on;
      const selected = Object.hasOwn(transitions || {}, event.type) ? transitions[event.type] : undefined;
      const next = step(snapshot, selected, event);
      return [next ? hasAlways ? settle(next, event) : next : snapshot, []];
    }
  };
}

export { createFSM, setup };
