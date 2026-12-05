import { s as storeValidationErrorSymbol } from './validationError-e8656d9a.js';

/** Error thrown by `validateSchemas()` when schema validation fails. */
class StoreValidationError extends Error {
  constructor(options) {
    super(getStoreValidationErrorMessage(options));
    this[storeValidationErrorSymbol] = true;
    this.reason = void 0;
    this.eventType = void 0;
    this.context = void 0;
    this.payload = void 0;
    this.issues = void 0;
    this.name = 'StoreValidationError';
    this.reason = options.reason;
    this.eventType = options.eventType;
    this.context = options.context;
    this.payload = options.payload;
    this.issues = options.issues;
  }
}
const isDevelopment = globalThis.process?.env?.NODE_ENV !== 'production';
function getStoreValidationErrorMessage(options) {
  switch (options.reason) {
    case 'invalidContext':
      return 'Invalid context';
    case 'invalidEvent':
      return `Invalid event "${options.eventType}"`;
    case 'invalidEmitted':
      return `Invalid emitted event "${options.eventType}"`;
    case 'unknownEvent':
      return `Unknown event "${options.eventType}"`;
    case 'unknownEmitted':
      return `Unknown emitted event "${options.eventType}"`;
    case 'asyncValidationUnsupported':
      return `Async schema validation is unsupported${options.eventType ? ` for event "${options.eventType}"` : ''}`;
  }
}
function isPromiseLike(value) {
  return !!value && typeof value.then === 'function';
}
function getPayload(event) {
  const {
    type: _,
    ...payload
  } = event;
  return payload;
}
function hasAnySchemas(schemas) {
  return !!(schemas?.context || schemas?.events || schemas?.emitted);
}
function validateSchema(schema, value, errorOptions) {
  const result = schema['~standard'].validate(value);
  if (isPromiseLike(result)) {
    throw new StoreValidationError({
      ...errorOptions,
      reason: 'asyncValidationUnsupported'
    });
  }
  if (result.issues) {
    throw new StoreValidationError({
      ...errorOptions,
      issues: result.issues
    });
  }
}
function validateEvent(event, schemas, eventTypes, unknownEvents) {
  const eventSchemas = schemas.events;
  if (!eventSchemas) {
    return;
  }
  const payload = getPayload(event);
  const schema = eventSchemas[event.type];
  if (!schema) {
    if (eventTypes?.includes(event.type)) {
      return;
    }
    if (unknownEvents === 'throw') {
      throw new StoreValidationError({
        reason: 'unknownEvent',
        eventType: event.type,
        payload
      });
    }
    return;
  }
  validateSchema(schema, payload, {
    reason: 'invalidEvent',
    eventType: event.type,
    payload
  });
}
function validateContext(context, schemas) {
  const schema = schemas.context;
  if (!schema) {
    return;
  }
  validateSchema(schema, context, {
    reason: 'invalidContext',
    context
  });
}
function validateEmitted(effect, schemas, unknownEmitted) {
  const emittedSchemas = schemas.emitted;
  if (!emittedSchemas) {
    return;
  }
  const payload = getPayload(effect);
  const schema = emittedSchemas[effect.type];
  if (!schema) {
    if (unknownEmitted === 'throw') {
      throw new StoreValidationError({
        reason: 'unknownEmitted',
        eventType: effect.type,
        payload
      });
    }
    return;
  }
  validateSchema(schema, payload, {
    reason: 'invalidEmitted',
    eventType: effect.type,
    payload
  });
}

/**
 * Validates schema-declared events, emitted events, and context at runtime.
 *
 * Validation is opt-in; stores with schemas only use those schemas for typing
 * and metadata unless this extension is applied.
 */
function validateSchemas(options = {}) {
  return logic => {
    const schemas = logic.schemas;
    if (!hasAnySchemas(schemas)) {
      if (isDevelopment) {
        console.warn('The "validateSchemas" store extension was used, but the store has no schemas to validate.');
      }
      return logic;
    }
    const validateContextEnabled = options.context ?? true;
    const validateEventsEnabled = options.events ?? true;
    const validateEmittedEnabled = options.emitted ?? true;
    const unknownEvents = options.unknownEvents ?? 'throw';
    const unknownEmitted = options.unknownEmitted ?? 'throw';
    return {
      ...logic,
      getInitialSnapshot() {
        const snapshot = logic.getInitialSnapshot();
        if (validateContextEnabled) {
          validateContext(snapshot.context, schemas);
        }
        return snapshot;
      },
      transition(snapshot, event) {
        if (validateEventsEnabled) {
          validateEvent(event, schemas, logic.eventTypes, unknownEvents);
        }
        const result = logic.transition(snapshot, event);
        const [nextSnapshot, effects] = result;
        if (validateContextEnabled) {
          validateContext(nextSnapshot.context, schemas);
        }
        if (validateEmittedEnabled) {
          for (const effect of effects) {
            if (typeof effect !== 'function') {
              validateEmitted(effect, schemas, unknownEmitted);
            }
          }
        }
        return result;
      }
    };
  };
}

export { StoreValidationError, validateSchemas };
