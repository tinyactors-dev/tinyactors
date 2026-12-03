export const clamp = value => Math.max(0, Math.min(1, value));
export function ease(value) {
  const x = clamp(value);
  return x * x * (3 - 2 * x);
}

export function node(tag, className = '', content = '') {
  const element = document.createElement(tag);
  element.className = className;
  element.textContent = content;
  return element;
}

export function svg(tag, attributes = {}) {
  const element = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [name, value] of Object.entries(attributes)) element.setAttribute(name, value);
  return element;
}

export function stage(host, kind, description) {
  const element = node('div', `motion motion--${kind}`);
  element.setAttribute('role', 'group');
  element.setAttribute('aria-label', description);
  host.replaceChildren(element);
  return element;
}

export function controller(seconds, draw) {
  if (!Number.isFinite(seconds) || seconds <= 0) throw new RangeError('seconds must be positive');
  const render = at => draw(clamp(at / seconds));
  render(0);
  return { seconds, render };
}
