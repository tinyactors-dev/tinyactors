// Single source of truth for soak profiles and scheduler cadence.

export const DEFAULT_DURATION_SEC = 300; // 5 minutes per run
export const DEFAULT_INTERVAL_SEC = 1800; // 30 minutes between scheduled starts (~16% duty cycle)

export const PROFILES = Object.freeze([
  Object.freeze({
    id: 'wasm-ecmascript',
    shortLabel: 'WASM · QuickJS',
    label: '@tinyactors/wasm · QuickJS',
    runtime: 'wasm',
    datamodel: 'ecmascript',
    tracing: 'off',
    defaultPopulation: 2000,
    envPopulationKey: 'SOAK_WASM_POPULATION',
  }),
  Object.freeze({
    id: 'napi-ecmascript',
    shortLabel: 'Node-API · QuickJS',
    label: '@tinyactors/node · QuickJS',
    runtime: 'napi',
    datamodel: 'ecmascript',
    tracing: 'off',
    defaultPopulation: 3000,
    envPopulationKey: 'SOAK_NAPI_POPULATION',
  }),
  Object.freeze({
    id: 'napi-node',
    shortLabel: 'Node-API · V8',
    label: '@tinyactors/node · V8',
    runtime: 'napi',
    datamodel: 'node',
    tracing: 'off',
    defaultPopulation: 3000,
    envPopulationKey: 'SOAK_NAPI_POPULATION',
  }),
  Object.freeze({
    id: 'napi-ecmascript-tracing',
    shortLabel: 'Node-API · OTLP',
    label: '@tinyactors/node · QuickJS + OTLP',
    runtime: 'napi',
    datamodel: 'ecmascript',
    tracing: 'on',
    defaultPopulation: 2000,
    envPopulationKey: 'SOAK_TRACING_POPULATION',
  }),
  Object.freeze({
    id: 'napi-hibernated-500k',
    shortLabel: '500k Hibernated',
    label: '@tinyactors/node · QuickJS · 500k Hibernated (SQLite)',
    runtime: 'napi',
    datamodel: 'ecmascript',
    tracing: 'off',
    defaultPopulation: 500000,
    resident: 2000,
    store: 'sqlite',
    envPopulationKey: 'SOAK_HIBERNATED_POPULATION',
  }),
]);

export function resolveProfiles(env = process.env) {
  return PROFILES.map((profile) => ({
    ...profile,
    population: Math.max(128, Number(env[profile.envPopulationKey]) || profile.defaultPopulation),
  }));
}

export function findProfile(id, profiles = PROFILES) {
  return profiles.find((profile) => profile.id === id) || null;
}
