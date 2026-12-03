import { node, svg } from './motion.mjs';

const options = [
  { title: 'Window', browser: 'window', redis: 'redis', frame: 'plain' },
  { title: 'Address bar', browser: 'address', redis: 'redis', frame: 'paper', redisStyle: 'ink' },
  { title: 'Browser tab', browser: 'tab', redis: 'stack', frame: 'paper' },
  { title: 'Globe', browser: 'globe', redis: 'red-stack', frame: 'plain' },
  { title: 'Desktop', browser: 'desktop', redis: 'disk', frame: 'paper' },
  { title: 'Mobile', browser: 'mobile', redis: 'red-block', frame: 'plain' },
  { title: 'Chrome', browser: 'chrome', redis: 'redis', frame: 'plain' },
  { title: 'Firefox', browser: 'firefox', redis: 'redis', frame: 'paper' },
  { title: 'Safari', browser: 'safari', redis: 'disk', frame: 'plain' },
  { title: 'Minimal', browser: 'minimal', redis: 'stack', frame: 'plain' },
];

const marks = {
  window: 'M3 5H29V27H3ZM3 12H29M7 8.5h.2m3 0h.2m3 0h.2M9 17H23M9 21H18',
  address: 'M3 6H29V26H3ZM3 13H29M7 9.5h.2M11 9.5H24M10 19l4 4 8-7',
  tab: 'M3 26V9H8L10 6H19L21 9H29V26ZM3 12H29M9 17H23M9 21H18',
  globe: 'M16 3a13 13 0 1 0 0 26 13 13 0 0 0 0-26ZM16 3c-7 6-7 20 0 26m0-26c7 6 7 20 0 26M4 13H28M4 19H28',
  desktop: 'M2 5H30V24H2ZM2 10H30M6 7.5h.2m3 0h.2m3 0h.2M16 24V28M11 28H21',
  mobile: 'M8 3H24Q26 3 26 5V27Q26 29 24 29H8Q6 29 6 27V5Q6 3 8 3ZM6 10H26M12 6.5H20M12 25H20',
  minimal: 'M5 8H27V24H5ZM5 13H27M9 10.5h.2m3 0h.2m3 0h.2',
  stack: 'M3 10L16 4 29 10 16 16ZM3 16L16 22 29 16M3 22L16 28 29 22',
  'red-stack': 'M3 11L16 4 29 11 16 18ZM3 17L16 24 29 17M3 23L16 30 29 23',
  disk: 'M5 9c0-3 5-5 11-5s11 2 11 5-5 5-11 5S5 12 5 9Zm0 0v14c0 3 5 5 11 5s11-2 11-5V9M5 16c0 3 5 5 11 5s11-2 11-5',
  'red-block': 'M3 10L16 4 29 10 16 16ZM3 10V22L16 28 29 22V10M16 16V28',
};

// Original brand marks are sourced from Devicon v2.17.0, alongside this module.
function mark(name, style) {
  if (Object.hasOwn(marks, name)) {
    return svg('path', { d: marks[name], class: 'capacity-choice-glyph' + (name.startsWith('red-') ? ' capacity-choice-glyph--red' : '') });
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
    frame.replaceChildren(mark(selected[name], name === 'redis' ? selected.redisStyle : ''));
    frame.parentElement.dataset.iconFrame = selected.frame;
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
