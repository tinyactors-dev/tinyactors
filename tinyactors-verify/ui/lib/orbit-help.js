import { escape as h, human } from './domain.js';

// Verify owns these sidecars. Only exact formatting tags survive, never
// attributes, URLs, embedded elements or content that could become markup.
export function formatted(value) {
  if (typeof value !== 'string') return '';
  return h(value).replace(/&lt;(\/?(?:p|strong|em|code|ol|ul|li|br))&gt;/g, '<$1>');
}

export async function loadHelp(name) {
  if (!/^[\w.-]+$/.test(name)) return {};
  try {
    const response = await fetch('/help/' + name + '.json');
    return response.ok ? await response.json() ?? {} : {};
  } catch { return {}; }
}

export function question(title, content) {
  const html = formatted(content);
  if (!html) return '';
  return `<details class="explanation"><summary aria-label="Help for ${h(title)}" title="Help for ${h(title)}"><verify-icon name="circle-question-mark"></verify-icon></summary>
    <div>${html}</div></details>`;
}

export function describe(state, help = {}, launch = () => '') {
  const actions = list => list.map(a => `<div class="rule"><small>Action</small>
    <span>${h(a.label)}</span>${question(a.label,help.actions?.[a.key])}</div>`).join('');
  const heading = (label,content) => content ? '<h3>'+label+'</h3>'+content : '';
  return `<div class="rules">
    <div class="rule"><small>State</small><strong>${h(human(state.id))}</strong>${question(state.id,help.states?.[state.id])}</div>
    ${heading('On entry', actions(state.entry))}
    ${heading('Transitions', state.transitions.map(t => `<section>
      <div class="rule"><small>When</small><span>${h(t.event || 'Automatic')}
      ${t.target ? '<verify-icon name="arrow-right"></verify-icon>'+h(human(t.target)) : ''}</span>
      ${question('transition ' + (t.event || t.target),help.transitions?.[t.key])}</div>
      ${t.guard ? `<div class="rule"><small>Guard</small><code>${h(t.guard)}</code>${question('guard '+t.guard,help.guards?.[t.key])}</div>` : ''}
      ${launch(t.event)}${actions(t.actions)}</section>`).join(''))}
    ${heading('On exit', actions(state.exit))}
  </div>`;
}
