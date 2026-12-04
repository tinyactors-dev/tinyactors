/**
 * The Standard Schema interface.
 *
 * @public
 */

/**
 * Schemas that can be declared for an individual state node.
 *
 * @public
 */

/**
 * A type-only Standard Schema produced by {@link types}.
 *
 * @public
 */

/**
 * Declares schema types for inference only — no runtime validation.
 *
 * Use in a machine's `schemas` when you want TypeScript types without pulling
 * in a schema library like Zod. The returned value is a valid Standard Schema
 * whose validation is the identity function, so it carries types but never
 * rejects input.
 *
 * @example
 *
 * ```ts
 * import { createMachine, types } from 'xstate';
 *
 * const machine = createMachine({
 *   schemas: {
 *     context: types<{ count: number }>(),
 *     events: {
 *       inc: types<{ by: number }>(),
 *       reset: types<void>()
 *     }
 *   },
 *   context: { count: 0 }
 *   // ...
 * });
 * ```
 *
 * Use `types<void>()` for events without a payload.
 * @public
 */
function types() {
  return {
    '~standard': {
      version: 1,
      vendor: 'xstate.types',
      validate: value => ({
        value: value
      })
    }
  };
}

/**
 * Returns true if the value is a type-only schema created by {@link types}.
 *
 * @public
 */
function isTypeSchema(value) {
  return !!value && typeof value === 'object' && '~standard' in value && value['~standard'].vendor === 'xstate.types';
}

// eslint-disable-next-line @typescript-eslint/no-namespace

export { isTypeSchema as i, types as t };
