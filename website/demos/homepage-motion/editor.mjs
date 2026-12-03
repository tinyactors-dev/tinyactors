import { node } from './motion.mjs';

export function promptEditor(title = 'Prompt editor', draft = 'Find where uploads are queued.') {
  const element = node('div', 'motion__editor');
  const header = node('div', 'motion__editor-head', title);
  const body = node('div', 'motion__draft');
  body.append(node('span', 'motion__prompt-mark', '›'), node('span', '', draft));
  const status = node('div', 'motion__status');
  const label = node('strong');
  status.append(node('i'), label);
  element.append(header, body, status);
  return { element, status, label };
}
