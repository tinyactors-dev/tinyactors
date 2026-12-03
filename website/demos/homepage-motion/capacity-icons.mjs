import { node, svg } from './motion.mjs';

const options = [
  { title: 'Drafting plate', browser: 'drawn-browser', redis: 'drawn-redis', frame: 'schematic' },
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

function line(d, className = 'ta-schematic-glyph') {
  return svg('path', { d, class: className });
}

// Layer drawings are centred on the same origin as the plain symbols.
// Closed faces, section hatching and fine projection lines match the terminals.
export function draftingLayerMark(role) {
  const drawing = svg('g', { class: 'capacity-drawing capacity-layer-drawing', 'data-layer-art': role, transform: 'translate(-27 -24) scale(.85)' });
  const section = 'ta-schematic-node capacity-drawing-section';
  const projection = 'capacity-drawing-projection';
  const hatch = 'capacity-schematic-hatch';
  if (role === 'socket') {
    drawing.append(
      line('M9 35H16M48 13H55M32 6V12M32 43V50', projection),
      line('M16 20L22 14H49V34L43 40H16Z', section),
      line('M16 20H43V38L40 41H16Z', 'ta-schematic-node'),
      line('M43 20L49 14M43 27l6-6m-6 12 6-6m-7 12 7-7', hatch),
      line('M22 20V10H26V20M33 20V10H37V20', 'ta-schematic-node'),
      line('M21 25H38V33L35 36H24L21 33ZM29 41V46'),
    );
  } else if (role === 'request') {
    drawing.append(
      line('M8 16V10H15M49 44H56V38', projection),
      line('M10 19L16 13H53V34L47 40H10Z', section),
      line('M10 19H47V40H10Z', 'ta-schematic-node'),
      line('M47 19L53 13M47 26l6-6m-6 12 6-6m-6 12 6-6', hatch),
      line('M16 26H40m-5-4 5 4-5 4M40 34H16m5-4-5 4 5 4'),
    );
  } else {
    drawing.append(
      line('M8 14V8H15M50 46H57V40', projection),
      line('M11 18L17 12H54V36L48 42H11Z', section),
      line('M11 18H48V42H11Z', 'ta-schematic-node'),
      line('M48 18L54 12M48 25l6-6m-6 12 6-6m-6 12 6-6', hatch),
      line('M17 30H42M24 30l6-7h12M24 30l6 7h12'),
      ...[23, 30, 37].map(cy => svg('circle', { cx: 42, cy, r: 1.5, class: 'ta-schematic-pad' })),
      svg('circle', { cx: 17, cy: 30, r: 1.5, class: 'ta-schematic-pad' }),
    );
  }
  return drawing;
}

function browserDrawing() {
  return [
    line('M9 15V8H16M48 54H55V47M4 19H9M9 48H4', 'capacity-drawing-projection'),
    line('M9 19L16 12H54V42L47 49H9Z', 'ta-schematic-node capacity-drawing-section'),
    line('M9 19H47V49H9Z', 'ta-schematic-node'),
    line('M47 19L54 12M47 26l7-7m-7 12 7-7m-7 12 7-7m-7 12 7-7', 'capacity-schematic-hatch'),
    line('M9 29H47M13 24h1m3 0h1m3 0h1m4-1h15v3H26Z'),
    line('M14 34h10v10H14ZM29 35h13m-13 4h13m-13 4h7', 'capacity-drawing-interior'),
  ];
}

function redisDrawing() {
  const plates = [25, 13, 1].map(y => {
    const layer = svg('g', { transform: `translate(0 ${y})` });
    layer.append(
      line('M8 17L32 6l24 11v5L32 33 8 22Z', 'ta-schematic-node capacity-drawing-section'),
      line('M8 17L32 6l24 11-24 11Z', 'ta-schematic-node'),
      line('M32 28v5', 'capacity-drawing-interior'),
      line('M35 30l6-6m0 4 6-7m0 4 6-7', 'capacity-schematic-hatch'),
    );
    return layer;
  });
  return [
    line('M5 18V42m54-24v24M27 58h10', 'capacity-drawing-projection'),
    ...plates,
    line('M17 18l7-3 7 3-7 3Zm14-6 7-3 7 3-7 3Zm2 9 7-3 7 3-7 3Z', 'capacity-drawing-interior'),
  ];
}

// Enlarged axonometric drawings share the original terminals' port positions.
function plateMark(browser, leadTo) {
  const isTerminal = leadTo !== undefined;
  const drawing = svg('g', {
    class: 'capacity-drawing',
    transform: isTerminal ? 'translate(-6 -6) scale(.6875)' : 'scale(.5)',
  });
  drawing.append(...(browser ? browserDrawing() : redisDrawing()));
  if (isTerminal) {
    const contact = browser ? 54 : 8;
    drawing.append(
      line(`M${contact} 32H${(leadTo + 6) / .6875}`),
      svg('circle', { cx: contact, cy: 32, r: 2, class: 'ta-schematic-pad' }),
    );
  }
  return drawing;
}

// Original brand marks are sourced from Devicon v2.17.0, alongside this module.
function mark(name, style, leadTo) {
  if (name.startsWith('drawn-')) return plateMark(name === 'drawn-browser', leadTo);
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
  const defaultOption = options.find(option => option.browser === 'chrome');
  let selected = defaultOption;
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
    input.checked = option === defaultOption;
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
