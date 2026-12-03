import { svg } from './motion.mjs';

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

// The selected marks are from Devicon v2.17.0, alongside this module.
export function capacityTerminalMark(name) {
  const logo = name === 'browser' ? 'chrome' : 'redis';
  return svg('image', {
    href: new URL(`capacity-${logo}.svg`, import.meta.url),
    x: -19, y: -19, width: 38, height: 38,
  });
}
