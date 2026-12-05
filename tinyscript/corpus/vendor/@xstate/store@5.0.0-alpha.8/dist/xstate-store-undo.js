import { a as appendInternalEventTypes, c as createEnqueueObject } from './store-1c917eb7.js';
import './validationError-e8656d9a.js';

// Internal: create undo/redo logic from existing logic (for .with() pattern)
function undoRedoFromLogic(logic, options) {
  const historyLimit = options?.strategy === 'snapshot' ? options.historyLimit ?? Infinity : Infinity;
  if (options?.strategy === 'snapshot') {
    const restore = (snapshot, historicalSnapshot, direction, past, future) => {
      if (!options.restore) {
        return [{
          ...snapshot,
          ...historicalSnapshot,
          past,
          future
        }, []];
      }
      const effects = [];
      const triggeredEvents = [];
      const enqueue = createEnqueueObject(effects, event => {
        triggeredEvents.push(event);
      });
      let triggeredSnapshot = {
        ...snapshot,
        ...historicalSnapshot,
        context: options.restore({
          current: snapshot.context,
          next: historicalSnapshot.context,
          direction
        }, enqueue)
      };
      for (const triggeredEvent of triggeredEvents) {
        const [nextTriggeredSnapshot, triggeredEffects] = logic.transition(triggeredSnapshot, triggeredEvent);
        triggeredSnapshot = nextTriggeredSnapshot;
        effects.push(...triggeredEffects);
      }
      return [{
        ...triggeredSnapshot,
        past,
        future
      }, effects];
    };

    // Snapshot strategy
    const enhancedLogic = {
      ...logic,
      eventTypes: appendInternalEventTypes(logic.eventTypes, ['undo', 'redo'], 'undoRedo'),
      getInitialSnapshot: () => ({
        ...logic.getInitialSnapshot(),
        past: [],
        future: []
      }),
      transition: (snapshot, event) => {
        if (event.type === 'undo') {
          const past = snapshot.past.slice();
          const future = snapshot.future.slice();
          if (!past.length) {
            return [snapshot, []];
          }
          const currentSnapshot = {
            status: snapshot.status,
            context: snapshot.context,
            output: snapshot.output,
            error: snapshot.error
          };
          const lastItem = past[past.length - 1];
          const lastTransactionId = lastItem.transactionId;
          let newSnapshot;
          if (lastTransactionId === undefined) {
            const item = past.pop();
            newSnapshot = item.snapshot;
            future.unshift({
              snapshot: currentSnapshot,
              transactionId: lastTransactionId
            });
          } else {
            const transactionSnapshots = [];
            while (past.length > 0 && past[past.length - 1].transactionId === lastTransactionId) {
              transactionSnapshots.unshift(past.pop());
            }
            newSnapshot = transactionSnapshots[0].snapshot;
            future.unshift({
              snapshot: currentSnapshot,
              transactionId: lastTransactionId
            });
          }
          return restore(snapshot, newSnapshot, 'undo', past, future);
        }
        if (event.type === 'redo') {
          const past = snapshot.past.slice();
          const future = snapshot.future.slice();
          if (!future.length) {
            return [snapshot, []];
          }
          const firstItem = future[0];
          const firstTransactionId = firstItem.transactionId;
          const currentSnapshot = {
            status: snapshot.status,
            context: snapshot.context,
            output: snapshot.output,
            error: snapshot.error
          };
          let newSnapshot;
          if (firstTransactionId === undefined) {
            newSnapshot = future.shift().snapshot;
          } else {
            while (future.length > 0 && future[0].transactionId === firstTransactionId) {
              newSnapshot = future.shift().snapshot;
            }
          }

          // Both stacks hold the snapshot that preceded the change, so a redo
          // pushes the snapshot it is moving away from, not the one it restores.
          past.push({
            snapshot: currentSnapshot,
            transactionId: firstTransactionId
          });
          const excessCount = past.length - historyLimit;
          if (excessCount > 0) {
            past.splice(0, excessCount);
          }
          return restore(snapshot, newSnapshot, 'redo', past, future);
        }
        const [state, effects] = logic.transition(snapshot, event);
        const isEventSkipped = options?.skipEvent?.(event, snapshot);
        if (isEventSkipped) {
          return [{
            ...state,
            past: snapshot.past,
            future: snapshot.future
          }, effects];
        }
        const currentSnapshot = {
          status: snapshot.status,
          context: snapshot.context,
          output: snapshot.output,
          error: snapshot.error
        };
        const lastPastSnapshot = snapshot.past[snapshot.past.length - 1]?.snapshot;
        const isEqual = lastPastSnapshot && options?.compare?.(lastPastSnapshot, currentSnapshot);
        if (isEqual) {
          return [{
            ...state,
            past: snapshot.past,
            future: []
          }, effects];
        }
        const past = snapshot.past.slice();
        past.push({
          snapshot: currentSnapshot,
          transactionId: options?.getTransactionId?.(event, snapshot)
        });
        const excessCount = past.length - historyLimit;
        if (excessCount > 0) {
          past.splice(0, excessCount);
        }
        return [{
          ...state,
          past,
          future: []
        }, effects];
      }
    };
    return enhancedLogic;
  }

  // Event strategy (default)

  const enhancedLogic = {
    ...logic,
    eventTypes: appendInternalEventTypes(logic.eventTypes, ['undo', 'redo'], 'undoRedo'),
    getInitialSnapshot: () => ({
      ...logic.getInitialSnapshot(),
      events: [],
      undoStack: []
    }),
    transition: (snapshot, event) => {
      if (event.type === 'undo') {
        const events = snapshot.events.slice();
        const undoStack = snapshot.undoStack.slice();
        if (!events.length) {
          return [snapshot, []];
        }
        const lastTransactionId = events[events.length - 1].transactionId;
        if (lastTransactionId === undefined) {
          const ev = events.pop();
          undoStack.push(ev);
        } else {
          while (true) {
            const ev = events.pop();
            undoStack.push(ev);
            if (!events.length || events[events.length - 1].transactionId !== lastTransactionId) {
              break;
            }
          }
        }
        let state = {
          ...logic.getInitialSnapshot(),
          events,
          undoStack
        };
        for (const {
          event: ev
        } of events) {
          const [newState] = logic.transition(state, ev);
          state = {
            ...newState,
            events,
            undoStack
          };
        }
        return [state, []];
      }
      if (event.type === 'redo') {
        const events = snapshot.events.slice();
        const undoStack = snapshot.undoStack.slice();
        if (!undoStack.length) {
          return [{
            ...snapshot,
            events,
            undoStack
          }, []];
        }
        const lastTransactionId = undoStack[undoStack.length - 1].transactionId;
        let state = {
          ...snapshot,
          events,
          undoStack
        };
        const allEffects = [];
        if (lastTransactionId === undefined) {
          const undoEvent = undoStack.pop();
          events.push(undoEvent);
          const [newState, effects] = logic.transition(state, undoEvent.event);
          state = {
            ...newState,
            events,
            undoStack
          };
          allEffects.push(...effects);
        } else {
          while (undoStack.length > 0 && undoStack[undoStack.length - 1].transactionId === lastTransactionId) {
            const undoEvent = undoStack.pop();
            events.push(undoEvent);
            const [newState, effects] = logic.transition(state, undoEvent.event);
            state = {
              ...newState,
              events,
              undoStack
            };
            allEffects.push(...effects);
          }
        }
        return [state, allEffects];
      }
      const [state, effects] = logic.transition(snapshot, event);
      const isEventSkipped = options?.skipEvent?.(event, snapshot);
      const events = isEventSkipped ? snapshot.events : snapshot.events.concat({
        event: event,
        transactionId: options?.getTransactionId?.(event, snapshot)
      });
      return [{
        ...state,
        events,
        undoStack: []
      }, effects];
    }
  };
  return enhancedLogic;
}

/**
 * Creates store logic with undo/redo functionality.
 *
 * Supports two strategies:
 *
 * - 'event' (default): Maintains event history and replays events
 * - 'snapshot': Maintains snapshot history for faster undo/redo
 *
 * @example
 *
 * ```ts
 * const store = createStore({
 *   context: { count: 0 },
 *   on: {
 *     inc: (ctx) => ({ count: ctx.count + 1 })
 *   }
 * }).with(undoRedo());
 *
 * store.trigger.inc();
 * store.trigger.undo(); // count = 0
 * ```
 *
 * @example
 *
 * ```ts
 * // Snapshot strategy
 * const store = createStore({
 *   context: { count: 0 },
 *   on: { inc: (ctx) => ({ count: ctx.count + 1 }) }
 * }).with(undoRedo({ strategy: 'snapshot', historyLimit: 10 }));
 * ```
 *
 * @returns Store extension with additional `undo` and `redo` event handlers
 */
// Overload: extension pattern (no config, just options)

// Implementation
function undoRedo(options) {
  return logic => undoRedoFromLogic(logic, options);
}

export { undoRedo };
