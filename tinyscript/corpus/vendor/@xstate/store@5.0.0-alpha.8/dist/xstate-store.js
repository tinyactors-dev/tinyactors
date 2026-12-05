import { b as createStoreTransition } from './store-1c917eb7.js';
export { i as createAsyncAtom, g as createAtom, h as createAtomConfig, k as createReducerAtom, j as createSourceAtom, d as createStore, e as createStoreConfig, f as createStoreLogic, l as isAtom } from './store-1c917eb7.js';
import './validationError-e8656d9a.js';

// From https://github.com/reduxjs/react-redux/blob/720f0ba79236cdc3e1115f4ef9a7760a21784b48/src/utils/shallowEqual.ts
function is(x, y) {
  if (x === y) {
    return x !== 0 || y !== 0 || 1 / x === 1 / y;
  } else {
    return x !== x && y !== y;
  }
}
function shallowEqual(objA, objB) {
  if (is(objA, objB)) return true;
  if (typeof objA !== 'object' || objA === null || typeof objB !== 'object' || objB === null) {
    return false;
  }
  const keysA = Object.keys(objA);
  const keysB = Object.keys(objB);
  if (keysA.length !== keysB.length) return false;
  for (let i = 0; i < keysA.length; i++) {
    if (!Object.prototype.hasOwnProperty.call(objB, keysA[i]) || !is(objA[keysA[i]], objB[keysA[i]])) {
      return false;
    }
  }
  return true;
}

/**
 * An actor logic creator which creates store [actor
 * logic](https://stately.ai/docs/actors#actor-logic) for use with XState.
 *
 * @param config An object containing the store configuration
 * @param config.context The initial context for the store, either a function
 *   that returns context based on input, or the context itself
 * @param config.schemas Optional standard-schema definitions used as type
 *   sources for context, events, and emitted events
 * @param config.on An object defining the transitions for different event types
 * @returns An actor logic creator function that creates store actor logic
 */

function fromStore(config) {
  const initialContext = config.context;
  const transition = createStoreTransition(config.on);
  const initialTransition = (input, _) => [{
    status: 'active',
    context: typeof initialContext === 'function' ? initialContext(input) : initialContext,
    output: undefined,
    error: undefined
  }, []];
  return {
    transition: (snapshot, event, actorScope) => {
      const [nextSnapshot, effects] = transition(snapshot, event);
      return [nextSnapshot, effects.map(effect => {
        if (typeof effect === 'function') {
          const action = (system = actorScope.self.system) => {
            const send = event => void system.sendEvent(actorScope.self, actorScope.self, event);
            return effect({
              send,
              trigger: new Proxy({}, {
                get: (_, eventType) => {
                  return payload => send({
                    type: eventType,
                    ...payload
                  });
                }
              }),
              getSnapshot: () => actorScope.self.getSnapshot()
            });
          };
          return {
            kind: 'action',
            type: 'effect',
            action,
            params: undefined,
            args: [],
            exec: action
          };
        }
        return {
          kind: 'emit',
          type: effect.type,
          source: actorScope.self,
          event: effect,
          params: undefined,
          args: [],
          exec: (system = actorScope.self.system) => system.emitEvent(actorScope.self, effect)
        };
      })];
    },
    initialTransition,
    getInitialSnapshot: (actorScope, input) => initialTransition(input)[0],
    getPersistedSnapshot: s => s,
    restoreSnapshot: s => s
  };
}

export { fromStore, shallowEqual };
