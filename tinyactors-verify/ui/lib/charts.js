// Compiled charts (scxmljs's model), by name.
import { compile, parseSCXML } from '@tinyactors/scxmljs/trusted';

const models = new Map();

// The chart's model, or undefined until it has compiled (then `onReady`).
export function chartModel(store, name, onReady) {
  if (!models.has(name)) {
    const source = store.charts[name]?.source;
    if (!source) return undefined;
    const entry = { model: undefined, waiting: [] };
    models.set(name, entry);
    Promise.resolve()
      // the picture needs the state tree, not the scripts a chart loads (`<script src>`), which the browser cannot fetch
      .then(() => compile(parseSCXML(source), { source, loader: () => '' }))
      .then((model) => { entry.model = model; for (const f of entry.waiting) f(model); entry.waiting = []; })
      .catch((error) => console.warn(`verify: chart ${name} does not compile:`, (error.problems ?? [error]).map((p) => p.message ?? String(p)).join("; ")));
  }
  const entry = models.get(name);
  if (!entry.model && onReady) entry.waiting.push(onReady);
  return entry.model;
}
export function forgetCharts() { models.clear(); }

// The ids of a model's states that are active, as nodes.
export const nodes = (model, ids = []) => ids.map((id) => model.byId.get(id)).filter(Boolean);
