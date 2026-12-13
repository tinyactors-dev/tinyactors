// What a part looks like when the world file says nothing (svg:fill, v:icon).
export const KIND = {
  application: { fill: '#8fa3ff', icon: 'orbit' },
  processor: { fill: '#4ade80', icon: 'database' },
  driver: { fill: '#fbbf24', icon: 'user' },
  monitor: { fill: '#fb7185', icon: 'shield-check' },
  link: { fill: '#7dd3fc', icon: 'cable' },
  verify: { fill: '#94a3b8', icon: 'dices' },
};

// A link's condition: its colour and icon, and how its line is drawn.
export const CONDITION = {
  up: { color: '#7dd3fc', icon: 'wifi' },
  down: { color: '#f43f5e', icon: 'wifi-off' },
  slow: { color: '#fbbf24', icon: 'snail' },
  failing: { color: '#fb923c', icon: 'zap-off' },
  lossy: { color: '#c084fc', icon: 'mail-x' },
  duplicating: { color: '#2dd4bf', icon: 'copy' },
  reordering: { color: '#f472b6', icon: 'shuffle' },
};

export const FAILURE = '#f43f5e';
export const isFailure = (name = '') => /^error\.|\.error$|fail|refused/.test(name);

export function rgb(hex) {
  const n = parseInt(hex.replace('#', '').padEnd(6, '0'), 16);
  return [(n >> 16) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255];
}
