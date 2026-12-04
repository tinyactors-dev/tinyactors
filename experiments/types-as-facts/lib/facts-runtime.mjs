// What an instrumented P calls: each fact P_t proved is asserted when P
// runs. A violation is a fact that did not hold: the analysis was unsound.
// A check that fails is the generic path a compiler would take instead,
// and the facts behind it are not asserted.

const state = { checks: new WeakMap(), counts: fresh(), violations: [] };

function fresh() {
  return { asserted: 0, fallbacks: 0, checksPassed: 0, checksFailed: 0 };
}

export function reset() {
  state.checks = new WeakMap();
  state.counts = fresh();
  state.violations = [];
}

export function results() {
  return { ...state.counts, violations: state.violations };
}

// Own data properties, in order; an object with an accessor has no layout.
function layoutOf(value) {
  if (value === null || typeof value !== "object" || Array.isArray(value)) return null;
  const descriptors = Object.getOwnPropertyDescriptors(value);
  for (const descriptor of Object.values(descriptors)) if (!("value" in descriptor)) return null;
  return Object.keys(value);
}

function kindHolds(value, kind) {
  if (kind === "any" || kind === undefined) return true;
  if (typeof kind === "object") return kind.in.includes(value);
  if (kind === "object") return value !== null && typeof value === "object" && !Array.isArray(value);
  if (kind === "array") return Array.isArray(value);
  if (kind === "null") return value === null;
  return typeof value === kind;
}

function matches(value, spec) {
  if (spec.value !== undefined) return kindHolds(value, spec.value);
  if (spec.array) return Array.isArray(value);
  const layout = layoutOf(value);
  if (layout === null) return false;
  return spec.any.some(
    (option) => option.keys.join(",") === layout.join(",") && option.keys.every((key) => kindHolds(value[key], option.kinds[key])),
  );
}

export function check(value, spec, site) {
  const ok = spec ? matches(value, spec) : false;
  if (ok) state.counts.checksPassed += 1;
  else state.counts.checksFailed += 1;
  if (value !== null && typeof value === "object") state.checks.set(value, ok);
  return value;
}

export function read(object, key, claim, site) {
  const value = object[key];
  if (claim.mode !== "proved") {
    if (state.checks.get(object) !== true) {
      state.counts.fallbacks += 1;
      return value;
    }
  }
  state.counts.asserted += 1;
  const layout = layoutOf(object);
  const layoutHolds = layout !== null && claim.layouts.some((candidate) => candidate.join(",") === layout.join(","));
  if (!layoutHolds || !kindHolds(value, claim.value)) {
    state.violations.push({ site, key, mode: claim.mode, expected: claim.layouts, actual: layout, value });
  }
  return value;
}
