import { node, svg } from './motion.mjs';

const options = [
  { title: 'Window', browser: 'window', redis: 'redis', frame: 'plain' },
  { title: 'Address bar', browser: 'address', redis: 'redis', frame: 'paper', redisStyle: 'ink' },
  { title: 'Browser tab', browser: 'tab', redis: 'stack', frame: 'paper' },
  { title: 'Globe', browser: 'globe', redis: 'layered', frame: 'plain' },
  { title: 'Desktop', browser: 'desktop', redis: 'disk', frame: 'paper' },
  { title: 'Mobile', browser: 'mobile', redis: 'memory-block', frame: 'plain' },
  { title: 'Chrome', browser: 'chrome', redis: 'redis', frame: 'plain' },
  { title: 'Firefox', browser: 'firefox', redis: 'redis', frame: 'paper' },
  { title: 'Safari', browser: 'safari', redis: 'disk', frame: 'plain' },
  { title: 'Minimal', browser: 'minimal', redis: 'stack', frame: 'plain' },
];

// On a 32-unit grid, a body is the component, a lead is its connection to
// the diagram, and hatching marks a storage or memory region.
const schematics = {
  window: {
    body: 'M3 6H29V25H3Z',
    detail: 'M3 12H29M6 9h1m2 0h1m2 0h1M7 16h6v5H7Zm10 0h8m-8 4h6',
    port: 29,
  },
  address: {
    body: 'M3 5H26L29 8V26H3Z',
    detail: 'M3 14H29M6 8h20v3H6Zm2 11h7l3-3h7',
    port: 29,
  },
  tab: {
    body: 'M3 9H8V5H17L21 9H29V25H3Z',
    detail: 'M3 12H29M6 16h10m-10 4h17M25 25v3H6',
    port: 29,
  },
  globe: {
    body: 'M5 4H24L28 8V28H5Z',
    detail: 'M16 8a8 8 0 1 0 0 16 8 8 0 1 0 0-16Zm0 0c-4 4-4 12 0 16m0-16c4 4 4 12 0 16M8 16h16',
    port: 28,
  },
  desktop: {
    body: 'M3 4H29V23H3Z',
    detail: 'M6 7h20v12H6Zm0 4h20m-10 12v4m-6 0h12',
    port: 29,
  },
  mobile: {
    body: 'M9 2H21l3 3v23l-2 2H9Z',
    detail: 'M12 7h9v16h-9Zm0 4h9m-6 15h3',
    port: 24,
  },
  minimal: {
    body: 'M4 8H28V24H4Z',
    detail: 'M4 13H28M7 10.5h1m2 0h1M8 18h16M8 21h7',
    port: 28,
  },
  stack: {
    body: 'M4 10l12-6 12 6v12l-12 6-12-6Z',
    detail: 'M4 10l12 6 12-6M4 16l12 6 12-6M16 22v6',
    hatch: 'M18 19l4-4m0 2 4-4',
    port: 4,
  },
  layered: {
    body: 'M4 8h24v17H4Z',
    detail: 'M4 13h24M4 22h24',
    hatch: 'M8 19l3-3m2 3 3-3m2 3 3-3m2 3 3-3',
    port: 4,
  },
  disk: {
    body: 'M4 8H25l3 3v14H4Z',
    detail: 'M4 22h24M8 13h16v6H8Z',
    hatch: 'M9 18l4-4m1 4 4-4m1 4 4-4',
    port: 4,
  },
  'memory-block': {
    body: 'M4 6H24l4 4v16H4Z',
    detail: 'M10 11h12v10H10ZM8 10v12m16-12v12',
    hatch: 'M12 18l5-5m0 6 4-4',
    port: 4,
  },
};

// Original brand marks are sourced from Devicon v2.17.0, alongside this module.
function mark(name, style, leadTo) {
  const drawing = schematics[name];
  if (drawing) {
    const symbol = svg('g', { class: 'capacity-schematic-mark' });
    if (leadTo !== undefined) {
      symbol.append(svg('path', { d: `M${drawing.port} 16H${leadTo}`, class: 'ta-schematic-glyph' }));
    }
    symbol.append(
      svg('path', { d: drawing.body, class: 'ta-schematic-node' }),
      svg('path', { d: drawing.detail, class: 'ta-schematic-glyph' }),
    );
    if (drawing.hatch) symbol.append(svg('path', { d: drawing.hatch, class: 'capacity-schematic-hatch' }));
    if (leadTo !== undefined) {
      symbol.append(svg('circle', { cx: drawing.port, cy: 16, r: 1.65, class: 'ta-schematic-pad' }));
    }
    return symbol;
  }
  return svg('image', {
    href: new URL('capacity-' + name + '.svg', import.meta.url), width: 32, height: 32,
    class: style === 'ink' ? 'capacity-choice-ink' : '',
  });
}

export function capacityIconPicker() {
  const terminals = [];
  let selected = options[0];
  const element = node('fieldset', 'capacity-icon-picker');
  element.id = 'capacity-icons';
  element.append(node('legend', '', 'Choose browser and Redis icons'));
  const grid = node('div', 'capacity-icon-picker__grid');
  element.append(grid);

  function draw(name, frame) {
    const glyph = selected[name];
    frame.replaceChildren(mark(glyph, name === 'redis' ? selected.redisStyle : '', name === 'browser' ? 39 : -7));
    frame.parentElement.dataset.iconFrame = schematics[glyph] ? 'schematic' : selected.frame;
  }

  options.forEach((option, i) => {
    const input = node('input');
    input.type = 'radio';
    input.name = 'capacity-icons';
    input.checked = i === 0;
    input.addEventListener('change', () => {
      selected = option;
      for (const [name, frame] of terminals) draw(name, frame);
    });
    const label = node('label');
    const icons = svg('svg', { viewBox: '0 0 76 32', 'aria-hidden': 'true' });
    const browser = mark(option.browser);
    const redis = svg('g', { transform: 'translate(44)' });
    redis.append(mark(option.redis, option.redisStyle));
    icons.append(browser, redis);
    const tile = node('span', 'capacity-icon-picker__tile');
    tile.append(icons, node('span', '', String(i + 1) + ' · ' + option.title));
    label.append(input, tile);
    grid.append(label);
  });

  return {
    element,
    attach(name, frame) {
      terminals.push([name, frame]);
      draw(name, frame);
    },
  };
}
