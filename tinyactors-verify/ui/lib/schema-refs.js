// Resolve a single form node lazily. A recursive property remains a
// reference until the person creates that child.
const base = 'https://verify.invalid/';
function merge(a,b) {
  const result = {...a,...b};
  if (a.properties || b.properties) result.properties = {...a.properties,...b.properties};
  if (a.required || b.required) result.required = [...new Set([...(a.required ?? []),...(b.required ?? [])])];
  return result;
}

export function resolver(root,documents = {},variables = {}) {
  const owners = new WeakMap();
  const registry = new Map();
  function index(node,url) {
    if (!node || typeof node !== 'object') return;
    owners.set(node,url);
    for (const child of Object.values(node)) index(child,url);
  }
  function register(name,doc) {
    const url = new URL(name,base).href;
    registry.set(url,doc);
    index(doc,url);
  }
  for (const [name,doc] of Object.entries(documents)) register(name,doc);
  register(root.$id || 'event.json',root);
  function resolve(node,seen = new Set()) {
    if (!node || typeof node !== 'object') return {};
    if (seen.has(node)) throw new Error('Circular schema alias');
    const chain = new Set(seen).add(node);
    let {$ref,allOf,...out} = node;
    if ($ref !== undefined) {
      const url = new URL($ref,owners.get(node) || base);
      const pointer = decodeURIComponent(url.hash.slice(1));
      url.hash = '';
      let def = registry.get(url.href);
      if (pointer && !pointer.startsWith('/')) throw new Error('Use a JSON Pointer for the reference');
      for (const part of pointer.split('/').slice(1)) {
        const key = part.replaceAll('~1','/').replaceAll('~0','~');
        def = def && Object.hasOwn(def,key) ? def[key] : undefined;
      }
      if (def === undefined) throw new Error('Unknown schema reference '+$ref);
      out = merge(resolve(def,chain),out);
    }
    for (const schema of allOf ?? []) out = merge(resolve(schema,chain),out);
    const values = variables[out['x-valuesFrom']];
    if (values && !out.enum) {
      const keys = Array.isArray(values) ? values : Object.keys(values);
      if (keys.length) out = {...out,examples:keys,default:keys[0]};
    }
    return out;
  }
  return schema => resolve(schema);
}
