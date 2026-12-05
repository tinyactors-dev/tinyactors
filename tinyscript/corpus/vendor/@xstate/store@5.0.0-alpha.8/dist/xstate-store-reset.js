import { a as appendInternalEventTypes } from './store-1c917eb7.js';
import './validationError-e8656d9a.js';

function resetFromLogic(logic, options) {
  const enhancedLogic = {
    ...logic,
    eventTypes: appendInternalEventTypes(logic.eventTypes, ['reset'], 'reset'),
    getInitialSnapshot: () => logic.getInitialSnapshot(),
    transition: (snapshot, event) => {
      if (event.type === 'reset') {
        const initialSnapshot = logic.getInitialSnapshot();
        const resetContext = options?.to ? options.to(initialSnapshot.context, snapshot.context) : initialSnapshot.context;
        return [{
          ...snapshot,
          context: resetContext
        }, []];
      }
      return logic.transition(snapshot, event);
    }
  };
  return enhancedLogic;
}

/**
 * Creates a store extension that adds a `reset` trigger to reset the store
 * context to its initial state.
 *
 * @example
 *
 * ```ts
 * import { reset } from '@xstate/store/reset';
 *
 * const store = createStore({
 *   context: { count: 0 },
 *   on: { inc: (ctx) => ({ count: ctx.count + 1 }) }
 * }).with(reset());
 *
 * store.trigger.inc();
 * store.trigger.reset(); // count = 0
 * ```
 *
 * @example
 *
 * ```ts
 * // Partial reset: keep some fields
 * const store = createStore({
 *   context: { count: 0, user: null as string | null },
 *   on: {
 *     inc: (ctx) => ({ ...ctx, count: ctx.count + 1 }),
 *     login: (ctx, e: { user: string }) => ({ ...ctx, user: e.user })
 *   }
 * }).with(
 *   reset({
 *     to: (initial, current) => ({ ...initial, user: current.user })
 *   })
 * );
 *
 * store.trigger.reset(); // resets count, keeps user
 * ```
 */
function reset(options) {
  return logic => resetFromLogic(logic, options);
}

export { reset };
