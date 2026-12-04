import { R as createInitEvent, S as assertValid, T as createDeadLetterEffect, w as XSTATE_STOP, U as createCustomEffect, V as XSTATE_LOGIC_EFFECT_START, W as XSTATE_LOGIC_EFFECT_RESOLVE, Y as XSTATE_LOGIC_EFFECT_REJECT, n as finalizeTransitionResult, Z as createEmitEffect, _ as createSendToEffect, $ as XSTATE_INIT, a0 as publishEmittedEvent, p as parseDelayToMilliseconds, s as systemLogicMetadata, N as runStep, j as createActor } from './createActor-5e70ff4b.development.esm.js';
export { E as createListenerLogic, F as createSubscriptionLogic } from './createActor-5e70ff4b.development.esm.js';

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

const effectStates = new WeakMap();
function getEffectState(self) {
  let state = effectStates.get(self);
  if (!state) {
    state = new Map();
    effectStates.set(self, state);
  }
  return state;
}
function executeLogicEffect(self, key, effect) {
  const state = getEffectState(self);
  if (key !== undefined && state.has(key)) {
    return;
  }
  const cleanup = effect();
  state.set(key ?? Symbol(), {
    cleanup: typeof cleanup === 'function' ? cleanup : undefined
  });
}
function cleanupLogicEffects(self) {
  const state = effectStates.get(self);
  if (!state) {
    return;
  }
  effectStates.delete(self);
  let failure;
  for (const {
    cleanup
  } of state.values()) {
    try {
      cleanup?.();
    } catch (error) {
      failure ??= {
        error
      };
    }
  }
  if (failure) throw failure.error;
}
function resolveContext(context, input) {
  return typeof context === 'function' ? context({
    input
  }) : context;
}

/** @public */

function createStepLogic(config) {
  const calculateTransition = (snapshot, event, actorScope) => {
    if (snapshot.status !== 'active') {
      return [snapshot, []];
    }
    if (event.type === XSTATE_STOP) {
      return [{
        ...snapshot,
        status: 'stopped',
        input: undefined
      }, [createCustomEffect('@xstate.cleanup', () => cleanupLogicEffects(actorScope.self))]];
    }
    if (event.type === XSTATE_LOGIC_EFFECT_START) {
      return [{
        ...snapshot,
        effects: {
          ...snapshot.effects,
          [event.key]: {
            status: 'active'
          }
        }
      }, []];
    }
    if (event.type === XSTATE_LOGIC_EFFECT_RESOLVE) {
      return [{
        ...snapshot,
        effects: {
          ...snapshot.effects,
          [event.key]: {
            status: 'done',
            output: event.output
          }
        }
      }, []];
    }
    if (event.type === XSTATE_LOGIC_EFFECT_REJECT) {
      return [{
        ...snapshot,
        effects: {
          ...snapshot.effects,
          [event.key]: {
            status: 'error',
            error: event.error
          }
        }
      }, []];
    }
    const effects = [];
    const trackedEffects = Object.create(null);
    const enqueueEffect = (key, exec) => {
      const recorded = snapshot.effects && Object.prototype.hasOwnProperty.call(snapshot.effects, key) ? snapshot.effects[key] : undefined;
      // Active process-local attachments must be recreated on restore. A
      // completed effect remains memoized; ordinary events never reattach.
      if (recorded && !(event.type === XSTATE_INIT && recorded.status === 'active')) {
        return;
      }
      effects.push(createCustomEffect('@xstate.effect', (runtime = actorScope.self.system) => executeLogicEffect(actorScope.self, key, () => exec(runtime)), {
        key
      }));
      trackedEffects[key] = {
        status: 'active'
      };
    };
    const enq = {
      emit: emitted => {
        effects.push(createEmitEffect(actorScope, emitted));
      },
      sendBack: sentEvent => {
        const parent = actorScope.self._parent;
        if (parent) {
          effects.push(createSendToEffect(actorScope, parent, sentEvent));
        }
      },
      raise: raisedEvent => {
        effects.push(createSendToEffect(actorScope, actorScope.self, raisedEvent));
      },
      effect: (keyOrExec, maybeExec) => {
        if (typeof keyOrExec === 'string') {
          enqueueEffect(keyOrExec, maybeExec);
          return;
        }
        const exec = keyOrExec;
        effects.push(createCustomEffect('@xstate.effect', (runtime = actorScope.self.system) => executeLogicEffect(actorScope.self, undefined, () => exec(runtime))));
      }
    };
    const patch = config.run({
      context: snapshot.context,
      event,
      input: snapshot.input,
      system: actorScope.system,
      self: actorScope.self,
      emit: actorScope.emit
    }, enq);
    const nextSnapshot = {
      ...snapshot,
      ...(patch || {})
    };
    if ('context' in snapshot || patch?.context !== undefined) {
      nextSnapshot.context = patch?.context ?? snapshot.context;
    }
    if (patch?.effects || Object.keys(trackedEffects).length) {
      nextSnapshot.effects = {
        ...snapshot.effects,
        ...patch?.effects,
        ...trackedEffects
      };
    }
    return finalizeTransitionResult(actorScope, snapshot, [nextSnapshot, effects]);
  };
  const transition = (snapshot, event, actorScope) => {
    if (config.validator) {
      const sourceRef = actorScope.self._lastSourceRef;
      const eventOrigin = sourceRef ? 'actor' : 'external';
      const error = config.validator.check({
        kind: 'event',
        logic,
        event,
        eventOrigin
      });
      if (error) {
        // Boundary fault: rejected (never delivered), not an actor error.
        return [snapshot, [createDeadLetterEffect(actorScope, sourceRef, event, 'invalidEvent', {
          issues: error.issues,
          error
        })]];
      }
    }
    const result = calculateTransition(snapshot, event, actorScope);
    if (config.validator) {
      assertValid(config.validator, {
        kind: 'result',
        logic,
        snapshot: result[0],
        effects: result[1]
      });
    }
    return result;
  };
  const logic = {
    id: config.id,
    config,
    validator: config.validator,
    transition,
    start: (snapshot, actorScope, options) => {
      if (!options?.restored) {
        return;
      }
      const [nextSnapshot, effects] = transition(snapshot, createInitEvent(snapshot.input), actorScope);
      Object.assign(snapshot, nextSnapshot);
      for (const effect of effects) {
        actorScope.actionExecutor(effect);
      }
    },
    initialTransition: (input, actorScope) => {
      if (config.validator) {
        assertValid(config.validator, {
          kind: 'input',
          logic,
          input
        });
      }
      const context = resolveContext(config.context, input);
      const snapshot = {
        status: 'active',
        output: undefined,
        error: undefined,
        input
      };
      if (context !== undefined) {
        snapshot.context = context;
      }
      return transition({
        ...snapshot
      }, createInitEvent(input), actorScope);
    },
    getInitialSnapshot: (actorScope, input) => logic.initialTransition(input, actorScope)[0],
    getPersistedSnapshot: snapshot => snapshot,
    restoreSnapshot: snapshot => snapshot
  };
  return logic;
}

const instanceStates = /* #__PURE__ */new WeakMap();
const XSTATE_CALLBACK_SEND_BACK = 'xstate.callback.sendBack';

/** @public */

/** @public */

/**
 * Represents an actor created by `createCallbackLogic`.
 *
 * The type of `self` within the actor's logic.
 *
 * @example
 *
 * ```ts
 * import { createCallbackLogic, createActor } from 'xstate';
 *
 * // The events the actor receives.
 * type Event = { type: 'someEvent' };
 * // The actor's input.
 * type Input = { name: string };
 *
 * // Actor logic that logs whenever it receives an event of type `someEvent`.
 * const logic = createCallbackLogic<Event, Input>(
 *   ({ self, input, receive }) => {
 *     self;
 *     // ^? CallbackActorRef<Event, Input>
 *
 *     receive((event) => {
 *       if (event.type === 'someEvent') {
 *         console.log(`${input.name}: received "someEvent" event`);
 *         // logs 'myActor: received "someEvent" event'
 *       }
 *     });
 *   }
 * );
 *
 * const actor = createActor(logic, { input: { name: 'myActor' } });
 * //    ^? CallbackActorRef<Event, Input>
 * ```
 *
 * @see {@link createCallbackLogic}
 * @public
 */

/** @public */

/** @public */

/**
 * An actor logic creator which returns callback logic as defined by a callback
 * function.
 *
 * @remarks
 * Useful for subscription-based or other free-form logic that can send events
 * back to the parent actor.
 *
 * Actors created from callback logic (“callback actors”) can:
 *
 * - Receive events via the `receive` function
 * - Send events to the parent actor via the `sendBack` function
 *
 * Callback actors are a bit different from other actors in that they:
 *
 * - Do not work with `onDone`
 * - Do not produce a snapshot using `.getSnapshot()`
 * - Do not emit values when used with `.subscribe()`
 * - Can not be stopped with `.stop()`
 *
 * @example
 *
 * ```typescript
 * const callbackLogic = createCallbackLogic(({ sendBack, receive }) => {
 *   let lockStatus = 'unlocked';
 *
 *   const handler = (event) => {
 *     if (lockStatus === 'locked') {
 *       return;
 *     }
 *     sendBack(event);
 *   };
 *
 *   receive((event) => {
 *     if (event.type === 'lock') {
 *       lockStatus = 'locked';
 *     } else if (event.type === 'unlock') {
 *       lockStatus = 'unlocked';
 *     }
 *   });
 *
 *   document.body.addEventListener('click', handler);
 *
 *   return () => {
 *     document.body.removeEventListener('click', handler);
 *   };
 * });
 * ```
 *
 * @param callback - The callback function used to describe the callback logic
 *   The callback function is passed an object with the following properties:
 *
 *   - `receive` - A function that can send events back to the parent actor; the
 *       listener is then called whenever events are received by the callback
 *       actor
 *   - `sendBack` - A function that can send events back to the parent actor
 *   - `input` - Data that was provided to the callback actor
 *   - `self` - The parent actor of the callback actor
 *   - `system` - The actor system to which the callback actor belongs The callback
 *       function can (optionally) return a cleanup function, which is called
 *       when the actor is stopped.
 *
 * @returns Callback logic
 * @see {@link CallbackLogicFunction} for more information about the callback function and its object argument
 * @see {@link https://stately.ai/docs/input | Input docs} for more information about how input is passed
 * @public
 */

function createCallbackLogic(callbackOrConfig) {
  const callback = typeof callbackOrConfig === 'function' ? callbackOrConfig : callbackOrConfig.run;
  const schemas = typeof callbackOrConfig === 'function' ? undefined : callbackOrConfig.schemas;
  const validator = typeof callbackOrConfig === 'function' ? undefined : callbackOrConfig.validator;
  const logic = createStepLogic({
    validator: validator && {
      check: request => request.kind === 'event' && request.event.type === XSTATE_CALLBACK_SEND_BACK ? undefined : validator.check(request)
    },
    schemas,
    context: undefined,
    run: (args, enq) => {
      const {
        event,
        input,
        self,
        system
      } = args;
      if (event.type === XSTATE_CALLBACK_SEND_BACK) {
        enq.sendBack(event.event);
        return;
      }
      const emit = args.emit;
      const callbackState = instanceStates.get(self);
      callbackState?.receivers?.forEach(receiver => receiver(event));
      enq.effect('callback', () => {
        const callbackState = {
          receivers: undefined,
          dispose: undefined
        };
        instanceStates.set(self, callbackState);
        callbackState.dispose = callback({
          input,
          system,
          self: self,
          sendBack: event => {
            if (self.getSnapshot().status === 'stopped') {
              return;
            }
            const parent = self._parent;
            if (parent) {
              system._relay(self, self, {
                type: XSTATE_CALLBACK_SEND_BACK,
                event
              });
            }
          },
          receive: listener => {
            callbackState.receivers ??= new Set();
            callbackState.receivers.add(listener);
          },
          emit: emit
        });
        return () => {
          instanceStates.delete(self);
          callbackState.receivers?.clear();
          callbackState.dispose?.();
        };
      });
    }
  });
  Object.assign(logic, {
    isInternalEventType: eventType => eventType === XSTATE_CALLBACK_SEND_BACK
  });
  return logic;
}

const XSTATE_OBSERVABLE_NEXT = 'xstate.observable.next';
const XSTATE_OBSERVABLE_ERROR = 'xstate.observable.error';
const XSTATE_OBSERVABLE_COMPLETE = 'xstate.observable.complete';

/** @public */

/** @public */

/**
 * Represents an actor created by `createObservableLogic` or
 * `createEventObservableLogic`.
 *
 * The type of `self` within the actor's logic.
 *
 * @example
 *
 * ```ts
 * import { createObservableLogic, createActor } from 'xstate';
 * import { interval } from 'rxjs';
 *
 * // The type of the value observed by the actor's logic.
 * type Context = number;
 * // The actor's input.
 * type Input = { period?: number };
 *
 * // Actor logic that observes a number incremented every `input.period`
 * // milliseconds (default: 1_000).
 * const logic = createObservableLogic<Context, Input>(
 *   ({ input, self }) => {
 *     self;
 *     // ^? ObservableActor<Event, Input>
 *
 *     return interval(input.period ?? 1_000);
 *   }
 * );
 *
 * const actor = createActor(logic, { input: { period: 2_000 } });
 * //    ^? ObservableActor<Event, Input>
 * ```
 *
 * @see {@link createObservableLogic}
 * @see {@link createEventObservableLogic}
 * @public
 */

/** @public */

/** @public */

/** @public */

/** @public */

/**
 * Observable actor logic is described by an observable stream of values. Actors
 * created from observable logic (“observable actors”) can:
 *
 * - Emit snapshots of the observable’s emitted value
 *
 * The observable’s emitted value is used as its observable actor’s `context`.
 *
 * Sending events to observable actors will have no effect.
 *
 * @example
 *
 * ```ts
 * import { createObservableLogic, createActor } from 'xstate';
 * import { interval } from 'rxjs';
 *
 * const logic = createObservableLogic((obj) => interval(1000));
 *
 * const actor = createActor(logic);
 *
 * actor.subscribe((snapshot) => {
 *   console.log(snapshot.context);
 * });
 *
 * actor.start();
 * // At every second:
 * // Logs 0
 * // Logs 1
 * // Logs 2
 * // ...
 * ```
 *
 * @param observableCreator A function that creates an observable. It receives
 *   one argument, an object with the following properties:
 *
 *   - `input` - Data that was provided to the observable actor
 *   - `self` - The parent actor
 *   - `system` - The actor system to which the observable actor belongs
 *
 *   It should return a {@link Subscribable}, which is compatible with an RxJS
 *   Observable, although RxJS is not required to create them.
 * @see {@link https://rxjs.dev} for documentation on RxJS Observable and observable creators.
 * @see {@link Subscribable} interface in XState, which is based on and compatible with RxJS Observable.
 * @public
 */

function createObservableLogic(observableCreatorOrConfig) {
  const observableCreator = typeof observableCreatorOrConfig === 'function' ? observableCreatorOrConfig : observableCreatorOrConfig.run;
  const schemas = typeof observableCreatorOrConfig === 'function' ? undefined : observableCreatorOrConfig.schemas;
  const validator = typeof observableCreatorOrConfig === 'function' ? undefined : observableCreatorOrConfig.validator;
  return createStepLogic({
    validator,
    schemas,
    context: undefined,
    run: (args, enq) => {
      const {
        event,
        input,
        self,
        system
      } = args;
      switch (event.type) {
        case XSTATE_OBSERVABLE_NEXT:
          {
            return {
              context: event.data
            };
          }
        case XSTATE_OBSERVABLE_ERROR:
          return {
            status: 'error',
            error: event.data,
            input: undefined,
            effects: {
              observable: {
                status: 'error',
                error: event.data
              }
            }
          };
        case XSTATE_OBSERVABLE_COMPLETE:
          return {
            status: 'done',
            input: undefined,
            effects: {
              observable: {
                status: 'done'
              }
            }
          };
      }
      if (event.type !== XSTATE_INIT) {
        return;
      }
      enq.effect((runtime = system) => {
        const actorSelf = self;
        const sendSelf = event => void runtime.sendEvent(actorSelf, actorSelf, event);
        const subscription = observableCreator({
          input,
          system,
          self: self,
          emit: event => void publishEmittedEvent(actorSelf, event, runtime)
        }).subscribe({
          next: value => {
            sendSelf({
              type: XSTATE_OBSERVABLE_NEXT,
              data: value
            });
          },
          error: err => {
            sendSelf({
              type: XSTATE_OBSERVABLE_ERROR,
              data: err
            });
          },
          complete: () => {
            sendSelf({
              type: XSTATE_OBSERVABLE_COMPLETE
            });
          }
        });
        return () => subscription.unsubscribe();
      });
    }
  });
}

/**
 * Creates event observable logic that listens to an observable that delivers
 * event objects.
 *
 * Event observable actor logic is described by an observable stream of
 * {@link https://stately.ai/docs/transitions#event-objects | event objects}.
 * Actors created from event observable logic (“event observable actors”) can:
 *
 * - Implicitly send events to its parent actor
 * - Emit snapshots of its emitted event objects
 *
 * Sending events to event observable actors will have no effect.
 *
 * @example
 *
 * ```ts
 * import {
 *   createEventObservableLogic,
 *   Subscribable,
 *   EventObject,
 *   createMachine,
 *   createActor
 * } from 'xstate';
 * import { fromEvent } from 'rxjs';
 *
 * const mouseClickLogic = createEventObservableLogic(
 *   () => fromEvent(document.body, 'click') as Subscribable<EventObject>
 * );
 *
 * const canvasMachine = createMachine({
 *   invoke: {
 *     // Will send mouse `click` events to the canvas actor
 *     src: mouseClickLogic
 *   }
 * });
 *
 * const canvasActor = createActor(canvasMachine);
 * canvasActor.start();
 * ```
 *
 * @param lazyObservable A function that creates an observable that delivers
 *   event objects. It receives one argument, an object with the following
 *   properties:
 *
 *   - `input` - Data that was provided to the event observable actor
 *   - `self` - The parent actor
 *   - `system` - The actor system to which the event observable actor belongs.
 *
 *   It should return a {@link Subscribable}, which is compatible with an RxJS
 *   Observable, although RxJS is not required to create them.
 * @public
 */

function createEventObservableLogic(lazyObservableOrConfig) {
  const lazyObservable = typeof lazyObservableOrConfig === 'function' ? lazyObservableOrConfig : lazyObservableOrConfig.run;
  const validator = typeof lazyObservableOrConfig === 'function' ? undefined : lazyObservableOrConfig.validator;

  // TODO: event types
  const logic = {
    config: lazyObservableOrConfig,
    validator,
    transition: (state, event, actorScope) => {
      if (state.status !== 'active') {
        return [state, []];
      }
      switch (event.type) {
        case XSTATE_OBSERVABLE_NEXT:
          {
            const parent = actorScope.self._parent;
            return [state, parent ? [createSendToEffect(actorScope, parent, event.data)] : []];
          }
        case XSTATE_OBSERVABLE_ERROR:
          return finalizeTransitionResult(actorScope, state, [{
            ...state,
            status: 'error',
            error: event.data,
            input: undefined,
            _subscription: undefined
          }, []]);
        case XSTATE_OBSERVABLE_COMPLETE:
          return finalizeTransitionResult(actorScope, state, [{
            ...state,
            status: 'done',
            input: undefined,
            _subscription: undefined
          }, []]);
        case XSTATE_STOP:
          state._subscription.unsubscribe();
          return [{
            ...state,
            status: 'stopped',
            input: undefined,
            _subscription: undefined
          }, []];
        default:
          return [state, []];
      }
    },
    initialTransition: (input, _) => {
      if (validator) {
        assertValid(validator, {
          kind: 'input',
          logic,
          input
        });
      }
      const snapshot = {
        status: 'active',
        output: undefined,
        error: undefined,
        context: undefined,
        input,
        _subscription: undefined
      };
      return [snapshot, []];
    },
    getInitialSnapshot: (actorScope, input) => logic.initialTransition(input, actorScope)[0],
    start: (state, {
      self,
      system,
      emit
    }) => {
      if (state.status === 'done') {
        // Do not restart a completed observable
        return;
      }
      state._subscription = lazyObservable({
        input: state.input,
        system,
        self,
        emit: event => {
          void emit(event);
        }
      }).subscribe({
        next: value => {
          if (self._parent) {
            system._relay(self, self, {
              type: XSTATE_OBSERVABLE_NEXT,
              data: value
            });
          }
        },
        error: err => {
          system._relay(self, self, {
            type: XSTATE_OBSERVABLE_ERROR,
            data: err
          });
        },
        complete: () => {
          system._relay(self, self, {
            type: XSTATE_OBSERVABLE_COMPLETE
          });
        }
      });
    },
    getPersistedSnapshot: ({
      _subscription,
      ...snapshot
    }) => snapshot,
    restoreSnapshot: snapshot => ({
      ...snapshot,
      _subscription: undefined
    })
  };
  Object.assign(logic, {
    isInternalEventType: eventType => eventType === XSTATE_OBSERVABLE_NEXT || eventType === XSTATE_OBSERVABLE_ERROR || eventType === XSTATE_OBSERVABLE_COMPLETE
  });
  return logic;
}

/** @public */

const XSTATE_ASYNC_RESOLVE = 'xstate.async.resolve';
const XSTATE_ASYNC_REJECT = 'xstate.async.reject';

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */

/** @public */
class TimeoutError extends Error {
  constructor(timeout) {
    super(`Async logic timed out after ${timeout}.`);
    this.name = 'TimeoutError';
  }
}

/**
 * The error type of async logic: the `schemas.error` output, plus
 * {@link TimeoutError} when a `timeout` is configured.
 *
 * @public
 */

/**
 * Contextual typing aid for the schema-free `createAsyncLogic` overload. It
 * never matches a call (`schemas: never`).
 *
 * TypeScript fixes the return type of a parameterless `run` the first time an
 * overload contextually types it, and the schema-free overload is checked
 * first. Configs without `schemas` are discriminated to the schema-free member,
 * so their output widens as usual. Configs with `schemas` see this member too:
 * its `TLiteralOutput` return keeps literals such as `{ kind: 'a' }` from
 * widening to `{ kind: string }` before the schema overloads check `run`
 * against `schemas.output`. The member cannot tell which schemas are present,
 * so input-only and error-only configs keep those literals as well.
 */

/**
 * Represents an actor created by `createAsyncLogic`.
 *
 * The type of `self` within the actor's logic.
 *
 * @example
 *
 * ```ts
 * import { createAsyncLogic, createActor } from 'xstate';
 *
 * // The actor's resolved output
 * type Output = string;
 * // The actor's input.
 * type Input = { message: string };
 *
 * // Actor logic that fetches the url of an image of a cat saying `input.message`.
 * const logic = createAsyncLogic<Output, Input>({
 *   run: async ({ input, self }, enq) => {
 *     self;
 *     // ^? AsyncActor<Output, Input>
 *     enq.emit({ type: 'request.start' });
 *
 *     const data = await fetch(
 *       `https://cataas.com/cat/says/${input.message}`
 *     );
 *     const url = await data.json();
 *     return url;
 *   }
 * });
 *
 * const actor = createActor(logic, { input: { message: 'hello world' } });
 * //    ^? AsyncActor<Output, Input>
 * ```
 *
 * @see {@link createAsyncLogic}
 */

/**
 * An actor logic creator which returns async logic as defined by an async
 * process that resolves or rejects after some time.
 *
 * Actors created from async actor logic can:
 *
 * - Output the resolved value of the async process
 * - Error with the rejected value of the async process
 * - Abort when stopped or timed out
 *
 * Sending events to async actors will have no effect.
 *
 * @example
 *
 * ```ts
 * const asyncLogic = createAsyncLogic({
 *   id: 'fetch-user',
 *   timeout: '30s',
 *   run: async ({ signal }, enq) => {
 *     enq.emit({ type: 'request.start' });
 *     const result = await fetch('https://example.com/...', {
 *       signal
 *     }).then((data) => data.json());
 *
 *     return result;
 *   }
 * });
 *
 * const asyncActor = createActor(asyncLogic);
 * asyncActor.subscribe((snapshot) => {
 *   console.log(snapshot);
 * });
 * asyncActor.start();
 * // => {
 * //   output: undefined,
 * //   status: 'active'
 * //   ...
 * // }
 *
 * // After promise resolves
 * // => {
 * //   output: { ... },
 * //   status: 'done',
 * //   ...
 * // }
 * ```
 *
 * @param asyncLogic A config object with a `run` function which returns a
 *   Promise, and accepts an object with the following properties:
 *
 *   - `input` - Data that was provided to the async actor
 *   - `self` - The async actor ref
 *   - `system` - The actor system to which the async actor belongs
 *   - `signal` - An abort signal for cancellation
 *
 *   `run` also receives an `enq` object with the following properties:
 *
 *   - `emit` - Emits an event that can be observed with `actor.on(...)`
 *
 * @see {@link https://stately.ai/docs/input | Input docs} for more information about how input is passed
 * @public
 */

// Last so that a `run` that does not match `schemas.output` reports the
// output mismatch. `input` is optional here only for that report: output-only
// configs match the output-only overload above first.

function createAsyncLogic(asyncLogic) {
  const config = asyncLogic;
  const logic = createStepLogic({
    id: config.id,
    validator: config.validator,
    schemas: config.schemas,
    context: undefined,
    run: ({
      event,
      input,
      self,
      system
    }, enq) => {
      switch (event.type) {
        case XSTATE_ASYNC_RESOLVE:
          {
            const resolvedValue = 'data' in event ? event.data : event.output;
            return {
              status: 'done',
              output: resolvedValue,
              input: undefined,
              effects: {
                async: {
                  status: 'done',
                  output: resolvedValue
                }
              }
            };
          }
        case XSTATE_ASYNC_REJECT:
          {
            const error = 'data' in event ? event.data : event.error;
            return {
              status: 'error',
              error,
              input: undefined,
              effects: {
                async: {
                  status: 'error',
                  error
                }
              }
            };
          }
      }
      if (event.type !== XSTATE_INIT) {
        return;
      }
      enq.effect((runtime = system) => {
        const actorSelf = self;
        const sendSelf = event => void runtime.sendEvent(actorSelf, actorSelf, event);
        const controller = new AbortController();
        const timeout = config.timeout;
        const timeoutMs = parseDelayToMilliseconds(timeout);
        if (timeout !== undefined && timeoutMs === undefined) {
          sendSelf({
            type: XSTATE_ASYNC_REJECT,
            data: new Error('Unable to resolve async actor timeout.')
          });
          return;
        }
        const timeoutId = timeoutMs === undefined ? undefined : system._clock.setTimeout(() => {
          if (self.getSnapshot().status !== 'active') {
            return;
          }
          controller.abort();
          sendSelf({
            type: XSTATE_ASYNC_REJECT,
            data: new TimeoutError(timeout)
          });
        }, timeoutMs);
        const clearTimeout = () => {
          if (timeoutId !== undefined) {
            system._clock.clearTimeout(timeoutId);
          }
        };
        const runBody = () => {
          // `run` is documented to return a promise, but nothing stops it
          // from throwing synchronously instead (e.g. a config/validation
          // check before the first `await`). Without this try/catch, that
          // throw escapes before `Promise.resolve` can wrap it, which skips
          // the `.then` rejection handler below — including its
          // `clearTimeout()` — and leaves the timeout timer (and `return`
          // cleanup) attached to a closure that never finishes executing.
          try {
            return Promise.resolve(config.run({
              input,
              system,
              self: self,
              signal: controller.signal
            }, {
              emit: event => void publishEmittedEvent(actorSelf, event, runtime),
              // Steps route through the runtime: a durable host that
              // implements `runStep` owns the step journal; otherwise the
              // built-in behavior memoizes into this actor's own snapshot,
              // self-sending through the same runtime as the other effects.
              step: (key, exec) => runtime.runStep ? Promise.resolve(runtime.runStep(actorSelf, key, exec)) : runStep(actorSelf, key, exec, sendSelf)
            }));
          } catch (err) {
            // Preserve the thrown value for the actor error event.
            // oxlint-disable-next-line typescript/prefer-promise-reject-errors
            return Promise.reject(err);
          }
        };
        // The whole body is one durable unit: a host that implements
        // `runLogic` journals it by the actor's address — or re-runs the
        // registered logic from (src, input) on a remote executor, ignoring
        // the closure. The default runs it here, unjournaled.
        const resolvedPromise = runtime.runLogic ? Promise.resolve(runtime.runLogic(actorSelf, runBody)) : runBody();
        resolvedPromise.then(response => {
          clearTimeout();
          if (self.getSnapshot().status !== 'active') {
            return;
          }
          sendSelf({
            type: XSTATE_ASYNC_RESOLVE,
            data: response
          });
        }, errorData => {
          clearTimeout();
          if (self.getSnapshot().status !== 'active') {
            return;
          }
          sendSelf({
            type: XSTATE_ASYNC_REJECT,
            data: errorData
          });
        });
        return () => {
          controller.abort();
          clearTimeout();
        };
      });
      return {
        effects: {
          async: {
            status: 'active'
          }
        }
      };
    }
  });
  Object.defineProperty(logic, systemLogicMetadata, {
    value: {
      kind: 'async',
      timeout: config.timeout,
      simulationCompletionEvent: data => ({
        type: XSTATE_ASYNC_RESOLVE,
        data
      })
    }
  });
  return logic;
}

const emptyLogic = /* #__PURE__ */createStepLogic({
  context: undefined,
  run: () => undefined
});

/** @public */
function createEmptyActor() {
  return createActor(emptyLogic);
}

export { TimeoutError, createAsyncLogic, createCallbackLogic, createEmptyActor, createEventObservableLogic, createObservableLogic, createStepLogic };
