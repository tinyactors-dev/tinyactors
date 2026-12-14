// Loading a world: the world file read (src/world.xsd), each application's
// charts compiled into one image (a directory, charts listed by path, a
// system manifest, or a .tai image), the charts that surround them
// compiled into one more, and every chart's source kept for the picture.

import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { basename, dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { compileCharts, compileSystem } from '@tinyactors/node';
import { compileFakes } from './fakes.mjs';
import { chartName, invokesChooser, readValid, rootName } from './xml.mjs';

const SCHEMA = readFileSync(new URL('./world.xsd', import.meta.url), 'utf8');
export const VERIFY_NS = 'https://tinyactors.dev/ns/verify';
const PREFIXES = { 'http://www.w3.org/1999/xhtml': 'html', 'http://www.w3.org/2000/svg': 'svg', [VERIFY_NS]: 'v' };
export const CONDITIONS = ['up', 'down', 'slow', 'failing', 'lossy', 'duplicating', 'reordering'];
// Verify's own runtime charts, when the world names none.
const RUNTIME = fileURLToPath(new URL('../charts/', import.meta.url));

// An element's own attributes, and its metadata (attributes in the HTML,
// SVG and Verify namespaces) keyed by prefix.
function split(element) {
  const own = {};
  const meta = {};
  for (const [key, value] of Object.entries(element.attributes)) {
    const match = /^\{(.*)\}(.*)$/.exec(key);
    if (!match) own[key] = value;
    else meta[`${PREFIXES[match[1]] ?? match[1]}:${match[2]}`] = value;
  }
  return { own, meta };
}

// `2s`, `500ms`, `5min`: a duration in the world file, in milliseconds.
const milliseconds = (text) => {
  const [, number, unit] = /^(\d+(?:\.\d+)?)(ms|s|min)$/.exec(text);
  return Number(number) * { ms: 1, s: 1000, min: 60_000 }[unit];
};

const params = (text, where) => {
  if (text === undefined) return {};
  try { return JSON.parse(text); } catch (error) { throw new Error(`${where}: params is not JSON: ${error.message}`); }
};

// The .scxml files under a directory, sorted by path (compileDir's order).
function scxmlUnder(dir) {
  const files = [];
  const walk = (at) => {
    for (const entry of readdirSync(at, { withFileTypes: true })) {
      const path = join(at, entry.name);
      if (entry.isDirectory()) walk(path);
      else if (entry.name.endsWith('.scxml')) files.push(path);
    }
  };
  walk(dir);
  return files.sort((a, b) => (relative(dir, a) < relative(dir, b) ? -1 : 1));
}

// Charts compiled together, `src` read relative to the document that names it.
async function compileFiles(files, surrounding) {
  const sources = [];
  for (const name of files) {
    const text = readFileSync(name, 'utf8');
    sources.push({name, text: surrounding ? await compileFakes(text) : text});
  }
  const resolver = (base, source) => readFileSync(resolve(dirname(base || files[0]), source), 'utf8');
  return compileCharts(sources, { resolver });
}

// The charts of a part as { image, charts: { name: { source, file } } }.
async function compilePart(src, base, surrounding = false) {
  const paths = src.trim().split(/\s+/).map((path) => resolve(base, path));
  for (const path of paths) if (!existsSync(path)) throw new Error(`${path} does not exist`);
  if (paths.length === 1 && paths[0].endsWith('.tai')) {
    // An image carries no SCXML text: the picture draws it from its structure.
    return { image: new Uint8Array(readFileSync(paths[0])), charts: {} };
  }
  let files;
  let compiled;
  if (paths.length === 1 && statSync(paths[0]).isDirectory()) {
    files = scxmlUnder(paths[0]);
    if (!files.length) throw new Error(`${paths[0]} holds no .scxml`);
    compiled = await compileFiles(files, surrounding);
  } else if (paths.length === 1 && (await rootName(readFileSync(paths[0], 'utf8'))) === 'system') {
    const manifest = paths[0];
    files = [];
    compiled = compileSystem({ name: manifest, text: readFileSync(manifest, 'utf8') }, {
      resolver: (from, source) => {
        const path = resolve(dirname(from || manifest), source);
        if (path.endsWith('.scxml')) files.push(path);
        return readFileSync(path, 'utf8');
      },
    });
  } else {
    files = paths;
    compiled = await compileFiles(files, surrounding);
  }
  const image = compiled.image;
  compiled.close();
  const charts = {};
  for (const file of files) {
    const source = readFileSync(file, 'utf8');
    charts[(await chartName(source)) ?? basename(file, '.scxml')] = { source, file };
  }
  return { image, charts };
}

// A source can publish to several monitors. Each monitor receives at most
// one copy, even if its subscriptions overlap. Runtime checks are global.
export function monitorSubscriptions(world, boundary = []) {
  const events = { errors: ['error'], answers: ['answered'], unanswered: ['forwarded', 'answered'], shadow: ['real', 'predicted'] };
  return [
    ...world.monitors.map(({name, subscriptions}) => ({name, subscriptions: subscriptions.filter(s => !s.on)})),
    ...boundary.map(name => ({ name, subscriptions: [{ from: '*', events: events[name] }] })),
  ];
}

// The world: what /api/world describes, the images to add, and what to spawn.
export async function loadWorld(path) {
  const file = statSync(path).isDirectory() ? join(path, 'world.xml') : path;
  const base = dirname(resolve(file));
  const root = await readValid(file, SCHEMA);
  const { own: worldAttributes, meta: worldMeta } = split(root);
  const presentation = join(base, 'presentation.json');
  const world = {
    file, base,
    presentation: existsSync(presentation) ? JSON.parse(readFileSync(presentation,'utf8')) : {},
    name: worldAttributes.name,
    system: worldAttributes.system,   // the host's; else the first application's, else verify
    seed: Number(worldAttributes.seed),
    meta: worldMeta,
    runtime: null,
    applications: [], processors: [], builtins: [], links: [], drivers: [], monitors: [], observers: [], picture: [], drives: [],
    charts: {},
  };
  const surrounding = new Set();
  const chartFile = (chart) => {
    const path = resolve(base, chart);
    surrounding.add(path);
    return path;
  };
  for (const element of root.children) {
    const { own, meta } = split(element);
    const where = `${file}: <${element.name}${own.name ? ` name="${own.name}"` : ''}>`;
    switch (element.name) {
      case 'runtime': world.runtime = resolve(base, own.src); break;
      case 'application':
        world.applications.push({
          name: own.name, src: own.src, next: own.next ?? null, system: own.system ?? null, meta,
          snapshots: own.snapshots ? milliseconds(own.snapshots) : null,
          snapshotsEvery: own.snapshotsEvery ? milliseconds(own.snapshotsEvery) : null,
          restored: own.restored ?? null,
          modules: own.modules ? resolve(base, own.modules) : null,
          actors: element.children.map((actor) => {
            const { own: a, meta: m } = split(actor);
            return { chart: a.chart, name: a.name, params: params(a.params, where), reads: params(a.reads, where), meta: m };
          }),
        });
        break;
      case 'processor':
        world.processors.push({ type: own.type, name: own.name ?? own.type, file: chartFile(own.chart), params: params(own.params, where), answers: params(own.answers, where), meta });
        break;
      case 'builtin': world.builtins.push({ type: own.type, processor: own.processor }); break;
      case 'link':
        world.links.push({
          id: own.id ?? `${own.from ?? '*'}>${own.to}`,
          type: own.type, from: own.from ?? null, to: own.to, actor: own.actor ?? null,
          chartFile: own.chart ? chartFile(own.chart) : null,
          condition: own.condition,
          conditions: own.conditions ? own.conditions.split(/\s+/) : CONDITIONS,
          notifications: own.notifications === 'true' || own.notifications === '1',
          params: params(own.params, where), meta,
        });
        break;
      case 'driver':
        world.drivers.push({ name: own.name ?? basename(own.chart, '.scxml'), file: chartFile(own.chart), count: Number(own.count), params: params(own.params, where), meta });
        break;
      case 'picture':
        world.picture.push({ observations: own.observations.split(/\s+/), reason: own.reason });
        break;
      case 'monitor':
        world.monitors.push({
          name: own.name ?? basename(own.chart, '.scxml'), file: chartFile(own.chart),
          subscriptions: element.children.map(child => {
            const { own: { from, on, events, as, data, states } } = split(child);
            const selector = on === 'change' ? data : ['enter','exit'].includes(on) ? states : events;
            if ([data,states,events].filter(v => v !== undefined).length > 1)
              throw new Error(`${where}: use exactly one of data, states or events`);
            if (!selector?.trim()) throw new Error(`${where}: a subscription needs a selector for ${on ?? 'events'}`);
            if (!on && as) throw new Error(`${where}: 'as' requires an 'on' trigger`);
            if (on === 'change' && !as) throw new Error(`${where}: name the change event with 'as'`);
            const names = selector.trim().split(/\s+/);
            if (!on) return {from, events: names};
            return {from, on, ...(as && {as}), ...(data && {data}), ...(states && {states: names}),
              events: events ? names : [as ?? on]};
          }),
          watches: own.watches ? own.watches.split(/\s+/) : [], params: params(own.params, where), meta,
        });
        break;
      case 'drive':
        world.drives.push({
          links: own.links.split(/\s+/), answer: own.answer ?? 'response',
          requests: element.children.filter((child) => child.name === 'request').map((request) => split(request).own)
            .map((r) => ({ event: r.event, method: r.method, path: r.path, body: r.body ?? null, type: r.type ?? null, json: r.json ? r.json.split(/\s+/) : null })),
          seeds: element.children.filter((child) => child.name === 'seed').map((seed) => split(seed).own)
            .map((s) => ({ path: s.path, into: s.into.split(/\s+/), param: s.param, each: s.each ?? null, detail: s.detail ?? null, token: s.token ?? null })),
        });
        break;
      case 'observer':
        world.observers.push({ name: own.name ?? basename(own.chart, '.scxml'), file: chartFile(own.chart), params: params(own.params, where), meta });
        break;
    }
  }

  world.system ??= world.applications.find((a) => a.system)?.system ?? 'verify';
  for (const application of world.applications) application.system ??= world.system;

  const sources = new Set(['library', ...world.applications.flatMap(a => [a.name,...a.actors.map(x=>x.name)]), ...[...world.processors, ...world.drivers, ...world.observers].map(p => p.name)]);
  for (const monitor of world.monitors) {
    for (const { from } of monitor.subscriptions) {
      if (!sources.has(from)) throw new Error(`${file}: monitor ${monitor.name} subscribes to unknown observation source ${from}`);
    }
  }

  // The parts' names are one namespace: links and monitors name them.
  // A link's `from` is a part, an application actor's name, or a prefix of
  // actors' names (`phone.*`), which only a run can check.
  const parts = new Set([...world.applications, ...world.processors, ...world.drivers, ...world.monitors, ...world.observers].map((part) => part.name));
  const actors = new Set(world.applications.flatMap((a) => a.actors.map((actor) => actor.name)));
  for (const link of world.links) {
    if (!parts.has(link.to)) throw new Error(`${file}: link ${link.id} names ${link.to}, which is no part of the world`);
    if (link.from !== null && !link.from.endsWith('*') && !parts.has(link.from) && !actors.has(link.from))
      throw new Error(`${file}: link ${link.id} names ${link.from}, which is no part or actor of the world`);
  }
  if (new Set(world.links.map((link) => link.id)).size !== world.links.length) throw new Error(`${file}: two links have one id (give one an id)`);
  for (const id of world.drives.flatMap((drive) => drive.links)) {
    if (!world.links.some((link) => link.id === id)) throw new Error(`${file}: <drive> names the link ${id}, which the world does not have`);
  }
  for (const seed of world.drives.flatMap((drive) => drive.seeds)) {
    for (const name of seed.into) if (!world.processors.some((p) => p.name === name)) throw new Error(`${file}: <seed path="${seed.path}"> seeds ${name}, which is no processor of the world`);
    if (seed.token && !world.links.some((link) => link.id === seed.token)) throw new Error(`${file}: <seed path="${seed.path}"> takes the token of ${seed.token}, which the world does not have`);
  }

  // An application's modules: the `modules` export of the file it names,
  // what its own host gives its "node" charts ({ name: { function } }).
  for (const application of world.applications.filter((a) => a.modules)) {
    if (!existsSync(application.modules)) throw new Error(`${file}: <application name="${application.name}"> names the modules ${application.modules}, which does not exist`);
    const exported = (await import(pathToFileURL(application.modules).href)).modules;
    if (!exported || typeof exported !== 'object') throw new Error(`${file}: ${application.modules} exports no \`modules\` object for <application name="${application.name}">`);
    application.moduleSet = exported;
  }

  // Images: each application's, then Verify's runtime charts, then the world's own.
  for (const application of world.applications) {
    const { image, charts } = await compilePart(application.src, base);
    application.image = image;
    application.charts = Object.keys(charts);
    application.files = Object.values(charts).map((chart) => chart.file);
    if (application.next) application.nextImage = (await compilePart(application.next, base)).image;
    for (const [name, chart] of Object.entries(charts)) world.charts[name] = { ...chart, group: application.name };
  }
  const runtimeDir = world.runtime ?? RUNTIME;
  if (existsSync(runtimeDir) && scxmlUnder(runtimeDir).length) {
    const { image, charts } = await compilePart(runtimeDir, base);
    world.runtimeImage = image;
    for (const [name, chart] of Object.entries(charts)) world.charts[name] = { ...chart, group: 'verify' };
  }
  // A world's charts may spawn charts of their own (a gateway its
  // exchanges): every chart beside one the file names is compiled with it.
  for (const path of [...surrounding]) {
    for (const sibling of readdirSync(dirname(path)).filter((f) => f.endsWith('.scxml')).sort()) surrounding.add(join(dirname(path), sibling));
  }
  if (surrounding.size) {
    const { image, charts } = await compilePart([...surrounding].join(' '), base, true);
    world.worldImage = image;
    const byFile = new Map(Object.entries(charts).map(([name, chart]) => [chart.file, name]));
    for (const part of [...world.processors, ...world.drivers, ...world.monitors, ...world.observers]) part.chart = byFile.get(part.file);
    for (const driver of [...world.drivers, ...world.processors]) driver.chooses = await invokesChooser(charts[driver.chart].source);
    for (const link of world.links) if (link.chartFile) link.chart = byFile.get(link.chartFile);
    for (const [name, chart] of Object.entries(charts)) world.charts[name] = { ...chart, group: 'world' };
  }
  for (const link of world.links) link.chart ??= 'link';
  return world;
}
