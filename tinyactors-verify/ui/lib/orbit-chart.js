// parseSCXML uses the browser's DOMParser and the same namespace rules as
// the chart viewer. Reading the structure never compiles or executes code.
import { parseSCXML, scxmlChildren, SCXML_NS } from '@tinyactors/scxmljs/trusted';

const attr = (element, name) => element.getAttribute(name) ?? '';
const children = element => scxmlChildren(element, element.namespaceURI);
const isState = element => ['state', 'parallel', 'final', 'history'].includes(element.localName);

// A label names the effect without disclosing expressions, inline scripts
// or the contents of a message. Dynamic values are known only at run time.
function actionLabel(element) {
  const get = name => attr(element, name);
  switch (element.localName) {
    case 'send': {
      const event = get('event') || 'an event';
      const to = get('target') || get('type');
      const delay = get('delay');
      return 'Send ' + event + (to ? ' to ' + to : '') + (delay ? ' after ' + delay : get('delayexpr') ? ' later' : '');
    }
    case 'raise': return 'Raise ' + (get('event') || 'an internal event');
    case 'assign': {
      const name = get('location').match(/^[\w$]+(?:\.[\w$]+)*/)?.[0];
      return name ? 'Set ' + name : 'Update a value';
    }
    case 'cancel': return get('sendid') ? 'Cancel ' + get('sendid') : 'Cancel a scheduled message';
    case 'script': return 'Run chart script';
    case 'if': return 'Check a condition';
    case 'foreach': return 'For each ' + (get('item') || 'item');
    case 'log': return get('label') ? 'Log ' + get('label') : 'Write to the log';
    default: return element.localName;
  }
}

const actions = (elements, path) => elements.map((element, i) => ({
  key: path + '/' + i, label: actionLabel(element),
}));

export async function orbitChart(store, actor) {
  const empty = { roots: [], byID: new Map() };
  if (!actor?.chart) return empty;
  try {
    const source = await store.chartSource(actor.chart);
    if (!source) return empty;
    const root = parseSCXML(source);
    if (root.localName !== 'scxml' || (root.namespaceURI && root.namespaceURI !== SCXML_NS)) return empty;
    const byID = new Map();
    function state(element) {
      const id = attr(element, 'id');
      const parts = children(element);
      const blocks = name => parts.filter(p => p.localName === name);
      // Only direct transitions count. An initial transition or one in
      // a nested state must never shift another state's action keys.
      const transitions = blocks('transition').map((t, i) => {
        const key = id + '/' + i;
        return { key, event: attr(t, 'event'), guard: attr(t, 'cond'), target: attr(t, 'target'), actions: actions(children(t), key) };
      });
      const node = {
        id, children: [], transitions,
        entry: actions(blocks('onentry').flatMap(children), id + '/entry'),
        exit: actions(blocks('onexit').flatMap(children), id + '/exit'),
      };
      if (id) byID.set(id, node);
      node.children = parts.filter(isState).map(state);
      return node;
    }
    return { roots: children(root).filter(isState).map(state), byID };
  } catch {
    // A watch may know only a compiled image without its source.
    return empty;
  }
}
