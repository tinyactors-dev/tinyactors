// The panel: renders a Reviewer's ViewState with the DOM and dispatches its
// commands (AGENTS.md, "The facade: Reviewer"). No framework: a skeleton
// built once (header, main, dock) whose parts are rebuilt only when the
// state they show changed, so the composer keeps its text, focus and caret,
// and the list its scroll position.
//
//   import { mountPanel } from './ui/panel.mjs';
//   const panel = mountPanel(shadowRoot, reviewer, { layout: 'sheet' });
//   panel.unmount();
//
// `root` is a ShadowRoot (the embedded widget) or an element such as
// document.body (the extension's side panel). The stylesheet goes into
// `root` as a <style data-cw-panel>; every selector is under `.cw-panel`,
// and `panelCSS` is exported for a host that adopts it itself.
//
// Words are the last tool: what an icon, a position, a typeface or a
// colour can say has no label (the name is in the tooltip and the
// aria-label), and actions appear where and when they apply.

import {
  createElement,
  ArchiveRestore, ArrowLeft, ArrowRight, ArrowUp, Check, ChevronDown, ChevronRight, CircleSlash, Copy, Download,
  Ellipsis, Eye, EyeOff, FileArchive, KeyRound, LoaderCircle, MessageSquare, MessagesSquare, Mic, Plus, SquarePen, UsersRound,
  MousePointerClick, Pencil, RefreshCw, RotateCcw, Settings, Sparkles, SquareDashedMousePointer, Trash2, TriangleAlert, Undo2, X,
  ScanEye, ListChecks, CircleCheck, Contrast, Circle, CirclePlus, MessageCircleQuestion, Signpost, ShieldQuestion, BookA, Link2,
  MessageCircle, UserPen, UserCheck, UserMinus, Globe, Megaphone, GraduationCap, Route, BookOpen, Lightbulb,
  WandSparkles, PenLine, Scissors, MoveRight, FilePlus, Split, CheckCheck,
  LayoutGrid, GitCompareArrows, House, ArrowUpRight, CircleX, ArrowDown,
} from 'lucide';
import { panelCSS } from './panel-css.mjs';
import { markPaths, markViewBox } from './mark.mjs';

export { panelCSS };

const SVG = 'http://www.w3.org/2000/svg';
const KEY_URL = 'https://aistudio.google.com/apikey';
const OPEN = new Set(['draft', 'transcribing', 'asking', 'suggested', 'previewing', 'failed']);
const STATES = {
  draft: { icon: MessageSquare, label: 'Note' },
  transcribing: { icon: Mic, label: 'Transcribing' },
  asking: { icon: LoaderCircle, label: 'Asking Gemini', spin: true },
  suggested: { icon: Sparkles, label: 'Suggestions ready' },
  previewing: { icon: Eye, label: 'Previewing on the page' },
  kept: { icon: Check, label: 'Kept' },
  dismissed: { icon: CircleSlash, label: 'Dismissed' },
  failed: { icon: TriangleAlert, label: 'Failed' },
};
// A reading's findings, by kind: an icon and the word for its tooltip.
const KINDS = {
  objection: { icon: MessageCircleQuestion, label: 'Objection unanswered' },
  task: { icon: Signpost, label: 'No next step' },
  doubt: { icon: ShieldQuestion, label: 'Claim without proof' },
  jargon: { icon: BookA, label: 'Jargon' },
  missing: { icon: CirclePlus, label: 'Missing' },
};
// A checklist item's status: a glyph and its word.
const COVER = {
  answered: { icon: CircleCheck, label: 'Answered' },
  partial: { icon: Contrast, label: 'Partly answered' },
  missing: { icon: Circle, label: 'Not answered' },
};
const FIELDS = [['wants', 'Wants'], ['tasks', 'Came to'], ['objections', 'Objections']];
// The kinds of page (a page's meta page-kind; the kind a need belongs on): an icon each, the word in its tooltip.
const PAGE_KINDS = {
  pitch: { icon: Megaphone, label: 'Pitch: deciding whether to adopt' },
  tutorial: { icon: GraduationCap, label: 'Tutorial: learning by doing' },
  'how-to': { icon: Route, label: 'How-to: reaching a goal' },
  reference: { icon: BookOpen, label: 'Reference: facts to look up' },
  explanation: { icon: Lightbulb, label: 'Explanation: reasons and limits' },
};
// A plan item's action: an icon each, the word in its tooltip.
const ACTIONS = {
  rewrite: { icon: PenLine, label: 'Rewrite here' },
  add: { icon: Plus, label: 'Add here' },
  cut: { icon: Scissors, label: 'Cut here' },
  link: { icon: Link2, label: 'A line and a link here' },
  move: { icon: MoveRight, label: 'Move to another page' },
  new: { icon: FilePlus, label: 'A new page' },
};
// A target as the plan shows it: the other page's short path.
const pathOf = (target) => { try { return new URL(target).pathname; } catch { return String(target); } };

// An audience's initials: the first letters of its first two words.
const initials = (name) => String(name || '?').split(/[\s-]+/).filter(Boolean).slice(0, 2).map((w) => w[0].toUpperCase()).join('');

// A checklist item as shown: its first letter capitalized when it starts
// with a word, never when it starts with code ("npm install", `x.y`, a
// path, a flag): the item itself is unchanged.
const COMMANDS = new Set(['npm', 'npx', 'pnpm', 'yarn', 'bun', 'node', 'deno', 'pip', 'pipx', 'uv', 'python', 'python3', 'git',
  'mise', 'cargo', 'go', 'make', 'cmake', 'docker', 'kubectl', 'curl', 'wget', 'brew', 'apt', 'gcc', 'clang', 'tsc', 'zig']);
export function displayItem(text) {
  const t = String(text ?? '');
  const first = t.match(/^[^\s]+/)?.[0] ?? '';
  const word = first.replace(/[,:;.!?]$/, '');
  if (!/^[a-z]/.test(word) || COMMANDS.has(word) || /[`./\\_@=()<>{}\[\]#$\d]/.test(word)) return t;
  return t[0].toUpperCase() + t.slice(1);
}

// Words removed and added between two texts, word by word (the longest
// common subsequence of their words and punctuation): [{text, op: '=' |
// '-' | '+'}], spaces kept with the token before them.
export function wordDiff(before, after) {
  // words and punctuation apart, so "libraries." → "libraries;" changes only the mark
  const split = (x) => String(x ?? '').match(/[\p{L}\p{N}'’_-]+\s*|[^\p{L}\p{N}\s]+\s*|\s+/gu) ?? [];
  const a = split(before);
  const b = split(after);
  const key = (w) => w.trim();
  const n = a.length;
  const m = b.length;
  const lcs = Array.from({ length: n + 1 }, () => new Uint16Array(m + 1));
  for (let i = n - 1; i >= 0; i--) for (let j = m - 1; j >= 0; j--) lcs[i][j] = key(a[i]) === key(b[j]) ? lcs[i + 1][j + 1] + 1 : Math.max(lcs[i + 1][j], lcs[i][j + 1]);
  const out = [];
  const push = (op, text) => { const last = out[out.length - 1]; if (last?.op === op) last.text += text; else out.push({ op, text }); };
  let i = 0;
  let j = 0;
  while (i < n && j < m) {
    if (key(a[i]) === key(b[j])) { push('=', b[j]); i++; j++; } else if (lcs[i + 1][j] >= lcs[i][j + 1]) push('-', a[i++]); else push('+', b[j++]);
  }
  while (i < n) push('-', a[i++]);
  while (j < m) push('+', b[j++]);
  return out;
}
const LENGTHS = [['short', 'Short'], ['medium', 'Medium'], ['long', 'Long']];
const TOOLS = [['search', 'Search the web', 'Google Search: answers cite the pages'], ['url', 'Read links', 'The model reads the pages a message names'], ['code', 'Run code', 'The model may compute with Python']];
const THINKING = [['low', 'Low'], ['medium', 'Medium'], ['high', 'High'], ['xhigh', 'Extra high']];
const PROMPTS = ['Tighten the headline', 'Which claims need a number?', 'Find sentences over 21 words'];
// What to ask a reader first: whether they stay, and what they still miss.
const READER_PROMPTS = ['What would make you close this tab?', 'What is missing for you?'];
const FIELD_LABELS = { name: 'Name', description: 'Who', knows: 'Knows', wants: 'Wants', tasks: 'Came to', objections: 'Objections' };
const FAILED = Symbol('failed');  // what send() resolves to when the reviewer refused the command
const HOLD_MS = 350;              // a press shorter than this toggles recording; a longer one is push-to-talk

// --- DOM helpers ------------------------------------------------------------

function h(tag, props, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(props ?? {})) {
    if (value == null || value === false) continue;
    if (key === 'class') node.className = value;
    else if (key.startsWith('on') && typeof value === 'function') node.addEventListener(key.slice(2), value);
    else if (key === 'value') node.value = value;
    else if (key === 'checked') node.checked = value;
    else node.setAttribute(key, value === true ? '' : value);
  }
  return append(node, children);
}

function append(node, children) {
  for (const child of children.flat(Infinity)) {
    if (child == null || child === false) continue;
    node.append(child instanceof Node ? child : String(child));
  }
  return node;
}

function icon(node, extra = '') {
  return createElement(node, { class: `cw-icon ${extra}`.trim(), 'aria-hidden': 'true', focusable: 'false' });
}

// An icon button: the label is its tooltip and its accessible name.
function iconButton(node, label, props = {}) {
  const { variant = '', spin = false, ...rest } = props;
  return h('button', { type: 'button', class: `cw-btn cw-btn--icon ${variant}`.trim(), 'aria-label': label, title: label, ...rest },
    icon(node, spin ? 'cw-spin' : ''));
}

function button(text, props = {}, node = null) {
  const { variant = '', ...rest } = props;
  return h('button', { type: 'button', class: `cw-btn ${variant}`.trim(), ...rest }, node && icon(node), text);
}

function mark() {
  const svg = document.createElementNS(SVG, 'svg');
  svg.setAttribute('viewBox', markViewBox);
  svg.setAttribute('aria-hidden', 'true');
  for (const d of markPaths) {
    const path = document.createElementNS(SVG, 'path');
    path.setAttribute('d', d);
    path.setAttribute('fill', 'currentColor');
    svg.append(path);
  }
  return svg;
}

function dots() {
  return h('span', { class: 'cw-dots', role: 'status', 'aria-label': 'Thinking', 'data-thinking': '' }, h('i'), h('i'), h('i'));
}

// Markdown-light: paragraphs, "- " lists, **bold**, *italic*, `code`.
// Text nodes only: nothing the model writes becomes markup.
function markdown(text) {
  const out = [];
  for (const block of String(text ?? '').trim().split(/\n{2,}/)) {
    const lines = block.split('\n');
    if (lines.every((line) => /^\s*[-*•]\s+/.test(line))) {
      out.push(h('ul', null, lines.map((line) => h('li', null, inline(line.replace(/^\s*[-*•]\s+/, ''))))));
    } else {
      const p = h('p');
      lines.forEach((line, i) => { if (i) p.append(h('br')); append(p, inline(line)); });
      out.push(p);
    }
  }
  return out;
}

function inline(text) {
  return text.split(/(\*\*[^*]+\*\*|`[^`]+`|\*[^*\s][^*]*\*)/).filter(Boolean).map((part) => {
    if (part.length > 4 && part.startsWith('**') && part.endsWith('**')) return h('strong', null, part.slice(2, -2));
    if (part.length > 2 && part.startsWith('`') && part.endsWith('`')) return h('code', null, part.slice(1, -1));
    if (part.length > 2 && part.startsWith('*') && part.endsWith('*')) return h('em', null, part.slice(1, -1));
    return part;
  });
}

function when(at) {
  const t = typeof at === 'number' ? at : Date.parse(at);
  return Number.isFinite(t) ? new Date(t).toLocaleString([], { dateStyle: 'medium', timeStyle: 'short' }) : '';
}

// How long ago, in a few characters: now, 5 min, 3 h, 2 d, then the date.
function ago(at) {
  const t = typeof at === 'number' ? at : Date.parse(at);
  if (!Number.isFinite(t)) return '';
  const minutes = Math.round((Date.now() - t) / 60000);
  if (minutes < 1) return 'now';
  if (minutes < 60) return `${minutes} min`;
  if (minutes < 60 * 24) return `${Math.round(minutes / 60)} h`;
  if (minutes < 60 * 24 * 7) return `${Math.round(minutes / 1440)} d`;
  return new Date(t).toLocaleDateString([], { month: 'short', day: 'numeric' });
}

function seconds(ms) {
  const s = Math.floor(ms / 1000);
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
}

// --- the panel ----------------------------------------------------------------

export function mountPanel(root, reviewer, { layout = 'sidebar', onTall = null } = {}) {
  if (layout !== 'sidebar' && layout !== 'sheet') throw new TypeError(`layout is 'sidebar' or 'sheet', not ${layout}`);
  const doc = root.ownerDocument ?? document;

  let style = root.querySelector?.(':scope > style[data-cw-panel]');
  const ownStyle = !style;
  if (ownStyle) {
    style = doc.createElement('style');
    style.setAttribute('data-cw-panel', '');
    style.textContent = panelCSS;
    root.prepend(style);
  }

  const panel = h('div', { class: 'cw-panel', 'data-layout': layout });
  if (root === doc.body) panel.classList.add('cw-in-page');

  // What the panel itself remembers; never the reviewer's state.
  const ui = {
    view: 'list',          // 'list' | 'chat' | 'settings' | 'reading' (an active annotation shows over list, chat and reading)
    reading: null,         // the audience whose checklist the 'reading' view shows
    itemOpen: null,        // the checklist item unfolded, its index
    showDone: null,        // the kept and dismissed annotations, folded under the open ones (null: open when nothing else is)
    menu: null,            // 'export' | 'more'
    scope: 'page',
    editing: null,         // the annotation whose own text is being written
    editDraft: '',
    showKey: false,
    keyDraft: '',
    voiceDraft: null,      // the voice's instructions being edited
    audienceOpen: null,    // the audience whose editor is open ('new' for a new one)
    audienceDraft: null,   // its fields being edited
    refreshing: false,
    confirmClear: false,
    suggestDraft: null,    // the audiences ticked in the page's suggestion row, before it is accepted
    suggestKey: null,      // the suggestion that draft belongs to
    planOpen: null,        // the plan item unfolded, its id
    whyOpen: null,         // the plan item whose placement's reason shows, its id
    siteCell: null,        // the site view's cell unfolded: 'audienceID|needID|url'
    sitePick: [],          // the pages ticked in the site view, to read
    criterionOpen: null,   // the criterion whose quote shows, its id
  };
  const rec = { active: false, toggled: false, pendingStart: false, downAt: 0, startedAt: 0, target: null, timer: 0 };
  const seen = new Set();  // ids already drawn, so only new cards and messages animate in
  const keys = {};
  let state = reviewer.getState();
  let lastPlace = null;
  let lastChosen = null;   // the card previewed when last drawn: a new one is scrolled into view, Keep with it
  let lastCount = 0;
  let alive = true;
  let scheduled = false;
  let pointer = '';        // the last press's pointerType: a touch opens no keyboard by itself
  let tall = false;        // the view wants room (the checklist, a reader's conversation): the sheet rises
  // elapsed seconds of whatever is under way ([data-since]: a reading), ticking without a rebuild
  const ticker = setInterval(() => {
    for (const node of panel.querySelectorAll('[data-since]')) node.textContent = `${Math.max(0, Math.round((Date.now() - Number(node.dataset.since)) / 1000))} s`;
  }, 1000);

  const send = (command) => {
    let result;
    try { result = reviewer.dispatch(command); } catch (error) { result = Promise.reject(error); }
    return Promise.resolve(result).catch((error) => {
      if (alive) toast(error?.message || `${command.type} failed`, 'error');
      return FAILED;
    });
  };

  const activeAnnotation = () => (state.activeID && ui.view !== 'settings'
    ? state.annotations?.find((a) => a.id === state.activeID) ?? null
    : null);

  // --- skeleton -----------------------------------------------------------------

  const lead = h('div', { class: 'cw-lead', style: 'display:flex' });
  const heading = h('div', { class: 'cw-heading' });
  const moreAnchor = h('div', { class: 'cw-anchor', 'data-anchor': 'more' },
    iconButton(Ellipsis, 'More', { 'aria-haspopup': 'menu', 'aria-expanded': 'false', 'data-menu': 'more', onclick: () => toggleMenu('more') }));
  const chatButton = iconButton(MessagesSquare, 'Page chat', {
    'data-action': 'chat', 'aria-pressed': 'false',
    onclick: () => go(ui.view === 'chat' ? 'list' : 'chat'),
  });
  const newChatButton = iconButton(SquarePen, 'New conversation', {
    'data-action': 'new-chat', onclick: () => send({ type: 'chat.new' }),
  });
  const planButton = iconButton(WandSparkles, 'Revise page', {
    'data-action': 'plan', 'aria-pressed': 'false',
    onclick: () => (ui.view === 'plan' ? go('list') : openPlan()),
  });
  const siteButton = iconButton(LayoutGrid, 'Site', {
    'data-action': 'site', 'aria-pressed': 'false',
    onclick: () => (ui.view === 'site' ? go('list') : go('site')),
  });
  const settingsButton = iconButton(Settings, 'Settings', {
    'data-action': 'settings', 'aria-pressed': 'false',
    onclick: () => go(ui.view === 'settings' ? 'list' : 'settings'),
  });
  const exportAnchor = h('div', { class: 'cw-anchor', 'data-anchor': 'export' },
    iconButton(Download, 'Export', { 'aria-haspopup': 'menu', 'aria-expanded': 'false', 'data-menu': 'export', onclick: () => toggleMenu('export') }));
  const header = h('header', { class: 'cw-header' }, lead, heading, moreAnchor, newChatButton, siteButton, planButton, chatButton, settingsButton, exportAnchor);

  // a div, not <main>: the host page keeps its one main landmark
  const main = h('div', { class: 'cw-main', tabindex: '-1' });
  const banner = h('div');
  const textarea = h('textarea', { rows: '1', 'aria-label': 'Message', enterkeyhint: 'send' });
  const recLine = h('div', { class: 'cw-rec', hidden: true, 'aria-live': 'polite' });
  const mic = iconButton(Mic, 'Hold to talk', { variant: 'cw-mic', 'aria-pressed': 'false', 'data-action': 'mic' });
  const sendButton = iconButton(ArrowUp, 'Send', { variant: 'cw-send', 'data-action': 'send', disabled: true });
  const pickButton = iconButton(SquareDashedMousePointer, 'Pick on the page', {
    variant: 'cw-pick', 'aria-pressed': 'false', 'data-action': 'pick', onclick: () => togglePick(),
  });
  const composer = h('div', { class: 'cw-composer' }, pickButton, textarea, recLine, mic, sendButton);
  const dock = h('div', { class: 'cw-dock' }, banner, composer);
  const toasts = h('div', { class: 'cw-toasts', 'aria-live': 'polite' });
  panel.append(header, main, dock, toasts);
  root.append(panel);

  function go(view) {
    ui.view = view;
    if (view !== 'settings') { ui.audienceOpen = null; ui.audienceDraft = null; ui.confirmClear = false; }
    ui.menu = null;
    if (view !== 'settings' && state.activeID) send({ type: 'deselect', id: state.activeID });
    render();
    focusLead();
  }

  // Pick mode: a tap on the page picks its text. Starting it leaves an open
  // annotation and the chat, so a message annotates the pick.
  function togglePick() {
    if (state.picking) { send({ type: 'pick.stop' }); return; }
    if (activeAnnotation()) send({ type: 'deselect', id: state.activeID });
    if (ui.view !== 'list') { ui.view = 'list'; render(); }
    send({ type: 'pick.start' });
  }

  function back() {
    const a = activeAnnotation();
    ui.menu = null;
    ui.editing = null;
    if (a) send({ type: 'deselect', id: a.id });
    else ui.view = 'list';
    render();
    focusLead();
  }

  function focusLead() {
    queueMicrotask(() => {
      if (!panel.contains(focused()) || focused() === main) (lead.querySelector('button') ?? main).focus({ preventScroll: true });
    });
  }

  function focused() {
    return root.activeElement ?? doc.activeElement;
  }

  // --- composer -----------------------------------------------------------------

  // Where a message goes: the active annotation, else a new annotation of
  // the selection (its note asks at once), else the page chat.
  function mode() {
    if (ui.view === 'settings') return { kind: 'none' };
    const a = activeAnnotation();
    if (a) return { kind: 'ask', id: a.id, busy: a.state === 'asking' || a.state === 'transcribing', target: a.id };
    if (ui.view !== 'chat' && state.selection && state.selection.fits !== false) return { kind: 'annotate', busy: false, target: 'page' };
    return { kind: 'chat', busy: !!state.chat?.busy, target: 'page' };
  }

  function canSend() {
    const m = mode();
    return m.kind !== 'none' && !m.busy && !!state.settings?.hasKey && state.status === 'ready' && textarea.value.trim() !== '';
  }

  function autosize() {
    textarea.style.height = 'auto';
    textarea.style.height = `${Math.min(textarea.scrollHeight, 168)}px`;
  }

  function submit() {
    if (!canSend()) return;
    const text = textarea.value.trim();
    const m = mode();
    textarea.value = '';
    autosize();
    if (m.kind === 'ask') send({ type: 'ask', id: m.id, text });
    else if (m.kind === 'annotate') annotate(text);
    else { ui.view = 'chat'; send({ type: 'chat', text }); }
    render();
  }

  // annotate resolves to the new annotation's id: open it, unless the
  // reviewer already did or the user went elsewhere meanwhile; then the
  // composer has the focus (but on touch, where it would raise a keyboard)
  function annotate(note) {
    const before = state.activeID;
    const typing = pointer !== 'touch';
    send(note ? { type: 'annotate', note } : { type: 'annotate' }).then((id) => {
      if (typeof id !== 'string' || !alive || ui.view === 'settings') return;
      if (state.activeID === before && state.activeID !== id) send({ type: 'select', id });
      if (typing) setTimeout(() => { if (alive && state.activeID === id && !textarea.hidden) textarea.focus({ preventScroll: true }); });
    });
  }

  textarea.addEventListener('input', () => { autosize(); sendButton.disabled = !canSend(); });
  textarea.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' && !event.shiftKey && !event.isComposing && event.keyCode !== 229) {
      event.preventDefault();
      submit();
    }
  });
  sendButton.addEventListener('click', submit);

  // Push-to-talk: press and hold records until release; a short tap
  // toggles (tap to start, tap to stop), for touch and the keyboard.
  function startRecording() {
    const m = mode();
    if (m.kind === 'none' || !state.settings?.hasKey) return;
    Object.assign(rec, { active: true, toggled: false, pendingStart: true, target: m.target, startedAt: performance.now() });
    clearInterval(rec.timer);
    rec.timer = setInterval(paintComposer, 500);
    send({ type: 'record.start', target: m.target });
    paintComposer();
  }
  function stopRecording() {
    if (!rec.active) return;
    Object.assign(rec, { active: false, toggled: false, pendingStart: false });
    clearInterval(rec.timer);
    send({ type: 'record.stop', target: rec.target });
    paintComposer();
  }
  mic.addEventListener('pointerdown', (event) => {
    if (event.button !== 0 || mic.disabled) return;
    event.preventDefault();
    if (rec.active) { stopRecording(); return; }
    rec.downAt = performance.now();
    try { mic.setPointerCapture(event.pointerId); } catch { /* not capturable */ }
    startRecording();
  });
  mic.addEventListener('pointerup', () => {
    if (!rec.active || rec.toggled) return;
    if (performance.now() - rec.downAt < HOLD_MS) { rec.toggled = true; paintComposer(); } else stopRecording();
  });
  mic.addEventListener('pointercancel', () => { if (rec.active && !rec.toggled) stopRecording(); });
  mic.addEventListener('contextmenu', (event) => event.preventDefault());
  mic.addEventListener('keydown', (event) => {
    if ((event.key === 'Enter' || event.key === ' ') && !event.repeat) {
      event.preventDefault();
      if (rec.active) stopRecording(); else { startRecording(); rec.toggled = true; paintComposer(); }
    }
  });

  function paintComposer() {
    const m = mode();
    const hasKey = !!state.settings?.hasKey;
    const recording = rec.active || state.recording?.state === 'recording';
    const transcribing = state.recording?.state === 'transcribing';
    dock.hidden = m.kind === 'none';
    // toasts sit above the composer, or at the bottom without one, never over a label
    toasts.style.bottom = `${(dock.hidden ? 0 : dock.offsetHeight) + 12}px`;

    composer.classList.toggle('is-recording', recording);
    textarea.hidden = recording || transcribing;
    recLine.hidden = !(recording || transcribing);
    if (recording) recLine.replaceChildren(h('span', { class: 'cw-rec-dot' }), seconds(performance.now() - (rec.startedAt || performance.now())));
    else if (transcribing) recLine.replaceChildren(icon(LoaderCircle, 'cw-spin'), h('span', { class: 'cw-sr' }, 'Transcribing'));

    const micLabel = recording ? (rec.toggled ? 'Send recording' : 'Release to send') : 'Hold to talk';
    mic.setAttribute('aria-pressed', String(recording));
    mic.setAttribute('aria-label', micLabel);
    mic.title = recording ? micLabel : 'Hold to talk, or tap to start and stop';
    mic.disabled = !hasKey || transcribing || state.status !== 'ready';

    textarea.placeholder = !hasKey ? 'Add a Gemini key in settings to ask'
      : state.picking && !state.selection ? 'Tap text on the page'
        : m.kind === 'chat' && state.chat?.audienceID ? 'Ask this reader'
          : { ask: 'Ask for a change', annotate: 'What should change?', chat: 'Ask about this page' }[m.kind] ?? '';
    pickButton.hidden = recording || transcribing;
    pickButton.disabled = state.status !== 'ready';
    pickButton.setAttribute('aria-pressed', String(!!state.picking));
    pickButton.setAttribute('aria-label', state.picking ? 'Stop picking' : 'Pick on the page');
    pickButton.title = state.picking ? 'Stop picking (Esc)' : 'Pick on the page';
    sendButton.disabled = !canSend();
  }

  // --- menus --------------------------------------------------------------------

  function toggleMenu(name) {
    ui.menu = ui.menu === name ? null : name;
    render();
    if (ui.menu) panel.querySelector('.cw-menu button:not([disabled])')?.focus();
  }

  function closeMenu(refocus) {
    const name = ui.menu;
    ui.menu = null;
    render();
    if (refocus) panel.querySelector(`[data-menu="${name}"]`)?.focus();
  }

  function exportMenu() {
    const building = state.exporting === 'building';
    const pageKept = (state.annotations ?? []).filter((a) => a.state === 'kept').length;
    const pageOpen = (state.annotations ?? []).filter((a) => OPEN.has(a.state)).length;
    const run = (to) => {
      ui.menu = null;
      render();
      send({ type: 'export', scope: ui.scope, to }).then((r) => {
        if (r !== FAILED) toast(to === 'clipboard' ? 'Copied for agent' : 'Work packet downloaded');
      });
    };
    // the count is what the export carries: the kept changes and the open items
    const scope = (value, text, kept, open) => h('button', {
      type: 'button', 'aria-pressed': String(ui.scope === value), 'data-scope': value,
      title: `${kept} kept · ${open} open`, 'aria-label': `${text}: ${kept} kept, ${open} open`,
      onclick: () => { ui.scope = value; render(); panel.querySelector(`[data-scope="${value}"]`)?.focus(); },
    }, text, h('span', { class: 'cw-count' }, kept + open));
    return h('div', { class: 'cw-menu', role: 'menu', 'aria-label': 'Export' },
      h('div', { class: 'cw-scope', role: 'group', 'aria-label': 'Scope' },
        scope('page', 'This page', pageKept, pageOpen), scope('all', 'All pages', state.totals?.kept ?? pageKept, state.totals?.open ?? pageOpen)),
      h('button', {
        type: 'button', class: 'cw-menu-item', role: 'menuitem', disabled: building, 'data-action': 'export-download',
        title: 'packet.xml, CHANGES.md and README.md', onclick: () => run('download'),
      }, icon(building ? LoaderCircle : FileArchive, building ? 'cw-spin' : ''), 'Download ZIP'),
      h('button', {
        type: 'button', class: 'cw-menu-item', role: 'menuitem', disabled: building, 'data-action': 'export-clipboard',
        title: 'CHANGES.md, for a coding agent', onclick: () => run('clipboard'),
      }, icon(Copy), 'Copy for agent'));
  }

  function moreMenu(a) {
    const item = (node, text, command, variant = '') => h('button', {
      type: 'button', class: `cw-menu-item ${variant}`.trim(), role: 'menuitem', 'data-action': command.type,
      onclick: () => { ui.menu = null; render(); send(command); },
    }, icon(node), text);
    return h('div', { class: 'cw-menu', role: 'menu', 'aria-label': 'Annotation' },
      a.anchorFound !== false && !a.pageLevel && item(MousePointerClick, 'Show on page', { type: 'select', id: a.id }),
      a.state === 'dismissed'
        ? item(ArchiveRestore, 'Reopen', { type: 'reopen', id: a.id })
        : item(CircleSlash, 'Dismiss', { type: 'dismiss', id: a.id }),
      h('div', { class: 'cw-menu-sep' }),
      item(Trash2, 'Delete', { type: 'delete', id: a.id }, 'cw-btn--danger'));
  }

  function placeMenus() {
    const a = activeAnnotation();
    for (const anchor of [exportAnchor, moreAnchor]) {
      const name = anchor.dataset.anchor;
      anchor.querySelector('[data-menu]').setAttribute('aria-expanded', String(ui.menu === name));
      const open = ui.menu === name && (name === 'export' || a);
      const key = open ? JSON.stringify([ui.scope, state.exporting, state.totals, name === 'more' ? [a.id, a.state, a.anchorFound] : state.annotations?.map((x) => x.state)]) : '';
      if (anchor.dataset.key === key) continue;
      anchor.dataset.key = key;
      anchor.querySelector(':scope > .cw-menu')?.remove();
      if (open) anchor.append(name === 'export' ? exportMenu() : moreMenu(a));
    }
  }

  // --- toasts -------------------------------------------------------------------

  function toast(text, tone = 'ok') {
    const node = h('div', { class: `cw-toast cw-toast--${tone}`, role: tone === 'error' ? 'alert' : 'status' },
      icon(tone === 'error' ? TriangleAlert : Check), h('span', null, text),
      iconButton(X, 'Dismiss', { onclick: () => node.remove() }));
    toasts.append(node);
    setTimeout(() => node.remove(), tone === 'error' ? 6000 : 3000);
  }

  // --- views --------------------------------------------------------------------

  function listView() {
    const view = h('div', { class: 'cw-view', 'data-view': 'list' });
    if (state.status === 'booting') {
      view.append(h('div', { class: 'cw-skeleton', role: 'status', 'aria-label': 'Loading' },
        h('i', { style: 'width:72%' }), h('i', { style: 'width:90%' }), h('i', { style: 'width:56%' })));
      return view;
    }
    if (state.status === 'error') {
      view.append(h('div', { class: 'cw-error', role: 'alert', style: 'margin:12px' }, icon(TriangleAlert),
        h('span', null, state.error ?? 'The reviewer stopped. Reload the panel.')));
    }
    if (!state.settings?.hasKey) {
      view.append(h('button', { type: 'button', class: 'cw-hintrow', 'data-action': 'add-key', onclick: () => go('settings') },
        icon(KeyRound), h('span', null, 'Add a Gemini key for rewrites'), icon(ChevronRight)));
    }
    // the suggestion leads the strip's row (one row of avatars, not two), or stands alone
    const suggestion = suggestionRow();
    const strip = audienceStrip();
    if (strip && suggestion) strip.prepend(suggestion);
    view.append(...[strip ?? suggestion].filter(Boolean));
    const all = state.annotations ?? [];
    const open = all.filter((a) => OPEN.has(a.state));
    const done = all.filter((a) => !OPEN.has(a.state));
    if (open.length === 0) {
      view.append(h('div', { class: 'cw-empty', style: done.length ? 'flex:none;padding:28px 24px' : null },
        h('button', {
          type: 'button', class: 'cw-empty-icon', 'data-action': 'pick-empty', 'aria-label': 'Pick on the page', title: 'Pick on the page',
          onclick: () => togglePick(),
        }, icon(SquareDashedMousePointer)), state.picking ? 'Tap text on the page' : 'Pick text on the page'));
    } else {
      view.append(h('ul', { class: 'cw-list', role: 'list', 'aria-label': 'Open' }, open.map((a) => h('li', null, row(a)))));
    }
    if (done.length) {
      const kept = done.filter((a) => a.state === 'kept').length;
      const dismissed = done.length - kept;
      const shown = ui.showDone ?? open.length === 0;
      view.append(h('button', {
        type: 'button', class: 'cw-disclosure', 'aria-expanded': String(shown), 'data-action': 'done',
        'aria-label': `Done: ${kept} kept, ${dismissed} dismissed`, title: `Done: ${kept} kept · ${dismissed} dismissed`,
        onclick: () => { ui.showDone = !shown; render(); },
      }, icon(ChevronRight, 'cw-chevron'), icon(Check), kept, dismissed > 0 && [icon(CircleSlash), dismissed]));
      if (shown) view.append(h('ul', { class: 'cw-list', role: 'list', 'aria-label': 'Done' }, done.map((a) => h('li', null, row(a)))));
    }
    return view;
  }

  function row(a) {
    const s = STATES[a.state] ?? STATES.draft;
    const chosen = a.suggestions?.find((x) => x.id === a.chosenID);
    const replaced = chosen && (a.state === 'previewing' || a.state === 'kept');
    const latest = a.suggestions?.[a.suggestions.length - 1];
    let sub = null;
    if (replaced) sub = h('span', { class: 'cw-row-sub is-change' }, chosen.text);
    else if (a.state === 'failed') sub = h('span', { class: 'cw-row-sub' }, a.error ?? 'Gemini did not answer');
    else if (a.note) sub = h('span', { class: 'cw-row-sub' }, a.note);
    else if (latest) sub = h('span', { class: 'cw-row-sub' }, latest.text);
    const missing = a.anchorFound === false;
    // a reading's finding: its kind as the icon, the audience's initials on it
    const kind = a.finding && KINDS[a.finding.kind];
    const who = a.finding && audienceOf(a.finding.audienceID);
    const quiet = kind && (a.state === 'draft' || a.state === 'suggested');
    return h('button', {
      type: 'button', class: `cw-row${replaced ? ' is-replaced' : ''}${missing ? ' is-quiet' : ''}${a.pageLevel ? ' is-page' : ''}`,
      'data-id': a.id, 'data-state': a.state, ...(kind ? { 'data-kind': a.finding.kind } : {}),
      title: `${kind ? `${kind.label} · ${who?.name ?? a.audiences?.[0] ?? 'audience'} · ` : ''}${s.label}${missing ? ' · no longer on the page' : ''}${a.pageLevel ? ' · to add' : ''}`,
      onclick: () => send({ type: 'select', id: a.id }),
    },
    h('span', { class: `cw-row-icon${kind ? ' is-finding' : ''}` },
      icon(missing ? TriangleAlert : quiet ? kind.icon : s.icon, s.spin && !quiet ? 'cw-spin' : ''),
      kind && h('span', { class: 'cw-initials', 'aria-hidden': 'true' }, initials(who?.name ?? a.audiences?.[0])),
      h('span', { class: 'cw-sr' }, kind ? `${kind.label}, ${who?.name ?? ''}: ${s.label}` : s.label)),
    h('span', { class: 'cw-row-text' }, h('span', { class: 'cw-row-original' }, a.original), sub));
  }

  // One message. A page chat's reply that made annotations links to them;
  // when its text only listed them (proposed), the links say it instead.
  // A spoken message carries a small mic; a reply that thought shows a
  // quiet "Thought for N s" that unfolds its summary; audience calls are
  // chips that open the audience in Settings.
  // In a conversation with an audience (`reader`), the model's messages are
  // the reader's: its avatar beside them, no assistant style.
  function message(m, reader = null) {
    const id = `m:${m.role}:${m.at}:${m.text.length}`;
    const made = (m.annotations ?? []).map((x) => state.annotations?.find((a) => a.id === x)).filter(Boolean);
    const as = m.role === 'user' ? 'user' : reader ? 'reader' : 'model';
    const node = h('div', { class: `cw-msg cw-msg--${as}${seen.has(id) ? '' : ' is-new'}`, title: reader && as === 'reader' ? `${reader.name} · ${when(m.at)}` : when(m.at) },
      as === 'reader' && h('span', { class: 'cw-avatar cw-msg-avatar', 'aria-hidden': 'true' }, initials(reader.name)),
      as === 'reader' && h('span', { class: 'cw-sr' }, `${reader.name}: `),
      m.thoughts && thought(m, id),
      !(m.proposed && made.length) && h('div', { class: `cw-msg-body${m.spoken ? ' is-spoken' : ''}` },
        m.spoken && h('span', { class: 'cw-spoken', title: 'Spoken' }, icon(Mic), h('span', { class: 'cw-sr' }, 'Spoken: ')),
        markdown(m.text)),
      made.length > 0 && h('div', { class: 'cw-links' }, made.map(link)),
      m.sources?.length > 0 && h('ol', { class: 'cw-sources', 'aria-label': 'Sources' }, m.sources.map((x, i) => h('li', null,
        h('a', { href: x.uri, target: '_blank', rel: 'noopener noreferrer', title: x.uri, 'data-source': '' },
          h('span', { class: 'cw-source-n' }, i + 1), h('span', null, x.title))))),
      m.audiences?.length > 0 && h('div', { class: 'cw-audience-chips' }, m.audiences.map(audienceChip)));
    seen.add(id);
    return node;
  }

  function thought(m, id) {
    const open = ui.thoughtsOpen?.has(id);
    const details = h('details', { class: 'cw-thought', open: !!open, 'data-thought': '' },
      h('summary', null, icon(ChevronRight, 'cw-chevron'), m.seconds ? `Thought for ${m.seconds} s` : 'Thoughts'),
      h('div', { class: 'cw-thought-body' }, markdown(m.thoughts)));
    details.addEventListener('toggle', () => {
      ui.thoughtsOpen ??= new Set();
      if (details.open) ui.thoughtsOpen.add(id); else ui.thoughtsOpen.delete(id);
    });
    return details;
  }

  function audienceChip(c) {
    const audiences = state.settings?.audiences ?? [];
    const audience = audiences.find((x) => x.id === c.id) ?? audiences.find((x) => x.name.toLowerCase() === c.name.toLowerCase());
    const active = audience && (state.settings?.audienceIDs ?? []).includes(audience.id);
    // a conversation the editor opened with an audience: its avatar and name, a tap opens it
    if (c.action === 'talk') {
      return h('button', {
        type: 'button', class: 'cw-audience-chip cw-talk-chip', 'data-action': 'open-talk', 'data-chat': c.chat ?? '', 'data-audience': audience?.id ?? '',
        disabled: !audience || !c.chat, title: `Talk to ${c.name}`, 'aria-label': `Talk to ${c.name}`,
        onclick: () => { ui.view = 'chat'; send({ type: 'chat.open', id: c.chat }); },
      }, h('span', { class: 'cw-avatar', 'aria-hidden': 'true' }, initials(c.name)), h('span', null, c.name));
    }
    // the reader refined itself: what changed unfolds, struck and new
    if (c.action === 'update') {
      const changes = c.changes ?? [];
      const details = h('details', { class: 'cw-update', 'data-update': '' },
        h('summary', { class: 'cw-audience-chip', title: changes.map((x) => FIELD_LABELS[x.field] ?? x.field).join(', ') },
          icon(UserPen), h('span', null, 'Audience updated')),
        h('dl', { class: 'cw-diff' }, changes.map((x) => [
          h('dt', null, FIELD_LABELS[x.field] ?? x.field),
          h('dd', null, x.before ? wordDiff(x.before, x.after).map((d) => (d.op === '-' ? h('del', null, d.text) : d.op === '+' ? h('ins', null, d.text) : d.text)) : h('ins', null, x.after))])));
      return details;
    }
    if (c.action === 'read') {
      return h('button', {
        type: 'button', class: 'cw-audience-chip', 'data-action': 'open-reading', 'data-audience': audience?.id ?? '',
        disabled: !audience, title: 'Read as this audience: its checklist', 'aria-label': `Reading as ${c.name}`,
        onclick: () => { if (audience) openReading(audience.id); },
      }, icon(ScanEye), h('span', null, c.name));
    }
    return h('button', {
      type: 'button', class: `cw-audience-chip${active ? ' is-active' : ''}`, 'data-action': 'open-audience', 'data-audience': audience?.id ?? '',
      disabled: !audience, title: `${c.action === 'define' ? 'Audience saved' : 'Writing for it'}${active ? ' · active' : ''}`,
      'aria-label': `Audience: ${c.name}`,
      onclick: () => { if (audience) { ui.audienceOpen = audience.id; ui.audienceDraft = null; go('settings'); } },
    }, icon(UsersRound), h('span', null, c.name));
  }

  // A clip being transcribed: the user's bubble, waiting for its words.
  function hearing() {
    return h('div', { class: 'cw-msg cw-msg--user', 'data-transcribing': '' },
      h('div', { class: 'cw-msg-body is-spoken' }, h('span', { class: 'cw-spoken' }, icon(Mic)), dots()));
  }

  // An annotation the page chat made: its text and the proposal. A tap
  // opens it and shows the proposal on the page.
  function link(a) {
    const s = a.suggestions?.find((x) => x.id === a.chosenID) ?? a.suggestions?.[0];
    return h('button', {
      type: 'button', class: 'cw-link', 'data-action': 'open-annotation', 'data-id': a.id,
      title: STATES[a.state]?.label ?? '', 'aria-label': `Open: ${a.original}`,
      onclick: () => openProposal(a),
    }, h('span', { class: 'cw-link-from' }, a.original),
    s && [icon(ArrowRight, 'cw-link-arrow'), h('span', { class: 'cw-link-to' }, s.text)]);
  }

  async function openProposal(a) {
    if (await send({ type: 'select', id: a.id }) === FAILED) return;
    const first = a.suggestions?.[0];
    if (a.state === 'suggested' && first && a.anchorFound !== false && !a.pageLevel) send({ type: 'preview', id: a.id, suggestionID: first.id });
  }

  function thread(messages, busy, transcribing, reader = null) {
    const list = h('div', { class: 'cw-thread', 'aria-live': 'polite' });
    for (const m of messages ?? []) list.append(message(m, reader));
    if (transcribing) list.append(hearing());
    else if (busy) {
      list.append(h('div', { class: `cw-msg cw-msg--${reader ? 'reader' : 'model'}` },
        reader && h('span', { class: 'cw-avatar cw-msg-avatar', 'aria-hidden': 'true' }, initials(reader.name)), dots()));
    }
    return list;
  }

  // The audience the open conversation is held with, or null (the editor).
  const readerOfChat = () => (state.chat?.audienceID ? audienceOf(state.chat.audienceID) ?? { id: state.chat.audienceID, name: '?' } : null);

  // Opens a conversation with an audience.
  function talkTo(id) {
    ui.menu = null;
    if (state.activeID) send({ type: 'deselect', id: state.activeID });
    ui.view = 'chat';
    render();
    return send({ type: 'talk', audienceID: id });
  }

  const hearingFor = (target) => state.recording?.state === 'transcribing' && state.recording.target === target;

  function chatView() {
    const chat = state.chat ?? { messages: [], busy: false };
    const view = h('div', { class: 'cw-view', 'data-view': 'chat' });
    const body = h('div', { class: 'cw-chat' });
    const transcribing = hearingFor('page') || (chat.busy && chat.messages?.at(-1)?.role !== 'user');
    const reader = readerOfChat();
    if (reader && !chat.messages?.length && !chat.busy) {
      // a new conversation with a reader: who they are, and what to ask them first
      body.append(h('div', { class: 'cw-empty cw-empty--reader', title: reader.description ?? '' },
        h('span', { class: 'cw-avatar cw-avatar--big', 'aria-hidden': 'true' }, initials(reader.name)),
        h('span', { class: 'cw-empty-name' }, reader.name),
        state.settings?.hasKey && h('div', { class: 'cw-chips' }, READER_PROMPTS.map((text) => h('button', {
          type: 'button', class: 'cw-chip', onclick: () => send({ type: 'chat', text }),
        }, text)))));
    } else if (!chat.messages?.length && !chat.busy) {
      body.append(h('div', { class: 'cw-empty' },
        h('span', { class: 'cw-empty-icon' }, icon(MessagesSquare)),
        'Ask Gemini about the whole page',
        state.settings?.hasKey && h('div', { class: 'cw-chips' }, PROMPTS.map((text) => h('button', {
          type: 'button', class: 'cw-chip', onclick: () => send({ type: 'chat', text }),
        }, text)))));
      const earlier = (chat.conversations ?? []).filter((c) => c.id !== chat.id);
      if (earlier.length) {
        body.append(h('ul', { class: 'cw-conversations', role: 'list', 'aria-label': 'Earlier conversations' }, earlier.map((c) => h('li', null,
          h('button', {
            type: 'button', class: 'cw-conversation', 'data-action': 'open-chat', 'data-chat': c.id,
            title: `${c.audienceID ? `${audienceOf(c.audienceID)?.name ?? '?'} · ` : ''}${when(c.at)}`,
            onclick: () => send({ type: 'chat.open', id: c.id }),
          }, c.audienceID && h('span', { class: 'cw-avatar', 'aria-hidden': 'true' }, initials(audienceOf(c.audienceID)?.name)),
          h('span', { class: 'cw-conversation-title' }, c.title), h('span', { class: 'cw-conversation-at' }, ago(c.at)))))));
      }
    } else {
      body.append(thread(chat.messages, chat.busy, transcribing, reader));
    }
    if (chat.error && !chat.busy) body.append(h('div', { class: 'cw-error', role: 'alert' }, icon(TriangleAlert), h('span', null, chat.error)));
    view.append(body);
    return view;
  }

  function detailView(a) {
    const hasKey = !!state.settings?.hasKey;
    const asking = a.state === 'asking';
    const missing = a.anchorFound === false;
    const chosen = a.suggestions?.find((x) => x.id === a.chosenID);
    const replaced = chosen && (a.state === 'previewing' || a.state === 'kept');
    const view = h('div', { class: 'cw-view', 'data-view': 'detail', 'data-id': a.id });
    const body = h('div', { class: 'cw-detail' });
    view.append(body);

    body.append(h('blockquote', {
      class: `cw-original${replaced ? ' is-replaced' : ''}${missing ? ' is-missing' : ''}${a.pageLevel ? ' is-page' : ''}`,
      title: missing ? 'No longer on the page' : a.pageLevel ? `Not on the page: to add${a.finding?.section ? ` under “${a.finding.section}”` : ''}` : null,
    }, a.pageLevel && h('span', { class: 'cw-add', role: 'img', 'aria-label': 'To add' }, icon(CirclePlus)), a.original,
    missing && h('span', { class: 'cw-missing', role: 'img', 'aria-label': 'No longer on the page' }, icon(TriangleAlert))));
    if (a.finding) body.append(findingLine(a));

    // the note: why, in the reviewer's words; quiet under the quote
    const note = h('textarea', {
      class: 'cw-note', rows: '1', 'data-focus-key': `note:${a.id}`, 'aria-label': 'Note',
      placeholder: 'Add a note', value: a.note ?? '',
    });
    const commit = () => { if (note.value !== (a.note ?? '')) send({ type: 'note', id: a.id, text: note.value }); };
    note.addEventListener('change', commit);
    note.addEventListener('keydown', (event) => { if (event.key === 'Enter' && (event.metaKey || event.ctrlKey)) { event.preventDefault(); note.blur(); } });
    body.append(note);

    // Then the conversation as it happened: each message, and after a
    // model's reply the suggestions it brought; the newest at the bottom.
    const messages = a.messages ?? [];
    const suggestions = a.suggestions ?? [];
    const flow = h('div', { class: 'cw-thread', 'aria-live': 'polite' });
    const cardsAfter = (n) => {
      const here = suggestions.filter((s) => (s.after ?? messages.length) === n);
      if (!here.length) return;
      // rewrites side by side, one per audience: a row to swipe on a phone, a stack beside the page
      const compare = here.some((s) => s.audienceID !== undefined);
      flow.append(h('div', { class: `cw-cards${compare ? ' cw-cards--compare' : ''}`, role: 'list', 'aria-label': compare ? 'Suggestions by audience' : 'Suggestions' },
        here.map((s) => card(a, s, missing || a.pageLevel))));
    };
    cardsAfter(0);
    messages.forEach((m, i) => { flow.append(message(m)); cardsAfter(i + 1); });
    if (ui.editing === a.id) flow.append(editor(a));
    if (a.state === 'transcribing') flow.append(hearing());
    if (asking) flow.append(h('div', { class: 'cw-msg cw-msg--model' }, dots()));
    if (flow.childNodes.length) body.append(flow);
    if (a.error && a.state !== 'failed') body.append(h('div', { class: 'cw-hint', role: 'status' }, a.error));

    if (a.state === 'failed') {
      body.append(h('div', { class: 'cw-error', role: 'alert' }, icon(TriangleAlert), h('span', null, a.error ?? 'Gemini did not answer.'),
        hasKey && iconButton(RotateCcw, 'Try again', { 'data-action': 'retry', onclick: () => send({ type: 'suggest', id: a.id }) })));
    }

    if (ui.editing !== a.id && !asking && a.state !== 'transcribing') {
      body.append(h('div', { class: 'cw-tools' },
        hasKey && (a.suggestions?.length
          ? iconButton(Sparkles, 'More suggestions', { disabled: asking, 'data-action': 'suggest', onclick: () => send({ type: 'suggest', id: a.id }) })
          : button('Suggest', { disabled: asking, 'data-action': 'suggest', onclick: () => send({ type: 'suggest', id: a.id }) }, Sparkles)),
        iconButton(Pencil, 'Write your own', {
          'data-action': 'write',
          onclick: () => { ui.editing = a.id; ui.editDraft = chosen?.text ?? a.original; render(); focusEditor(); },
        })));
    }
    return view;
  }

  // A suggestion: its text, set as copy. A tap previews it on the page;
  // the previewed one unfolds its reason and Keep. Edit waits in the corner
  // until the card is hovered or focused.
  function card(a, s, missing) {
    const previewing = s.id === a.chosenID && a.state === 'previewing';
    const kept = s.id === a.chosenID && a.state === 'kept';
    const canPreview = !missing && !previewing && !kept && !['asking', 'dismissed', 'kept'].includes(a.state);
    const fresh = !seen.has(`s:${s.id}`);
    seen.add(`s:${s.id}`);
    const why = s.own ? 'Your version' : s.rationale;
    // a rewrite for one audience carries its avatar, one for everyone none
    const who = s.audienceID ? audienceOf(s.audienceID) : null;
    const corner = h('div', { class: 'cw-card-corner' });
    if (kept) {
      corner.append(h('span', { class: 'cw-kept-mark', title: 'Kept' }, icon(Check), h('span', { class: 'cw-sr' }, 'Kept')));
    } else if (!previewing) {
      corner.append(iconButton(Pencil, 'Edit', {
        variant: 'cw-reveal', 'data-action': 'edit-suggestion',
        onclick: () => { ui.editing = a.id; ui.editDraft = s.text; render(); focusEditor(); },
      }));
    }
    const actions = h('div', { class: 'cw-actions' });
    if (previewing) {
      actions.append(
        iconButton(Undo2, 'Undo', { 'data-action': 'undo', onclick: () => send({ type: 'undo', id: a.id }) }),
        button('Keep', { variant: 'cw-btn--primary', 'data-action': 'keep', onclick: () => send({ type: 'keep', id: a.id }) }, Check));
    } else if (kept) {
      actions.append(iconButton(Undo2, 'Undo', { 'data-action': 'undo', onclick: () => send({ type: 'undo', id: a.id }) }));
    }
    const hasActions = actions.childNodes.length > 0;
    return h('article', {
      class: `cw-card${previewing ? ' is-chosen' : ''}${kept ? ' is-kept' : ''}${fresh ? ' is-new' : ''}${s.audienceID !== undefined ? ' is-for' : ''}`,
      role: 'listitem', 'data-suggestion': s.id, ...(s.audienceID !== undefined ? { 'data-for': s.audienceID ?? 'everyone' } : {}),
      ...(s.audienceID !== undefined ? { title: who ? `For ${who.name}` : 'For everyone' } : {}),
    },
    s.audienceID && h('span', { class: 'cw-avatar cw-card-who', 'aria-hidden': 'true' }, initials(who?.name)),
    s.audienceID !== undefined && h('span', { class: 'cw-sr' }, who ? `For ${who.name}: ` : 'For everyone: '),
    h('button', {
      type: 'button', class: 'cw-card-pick', 'data-action': 'preview',
      'aria-disabled': String(!canPreview), 'aria-pressed': String(previewing || kept),
      title: canPreview ? 'Preview on the page' : (a.pageLevel ? 'Text to add' : missing ? 'No longer on the page' : null),
      onclick: () => { if (canPreview) send({ type: 'preview', id: a.id, suggestionID: s.id }); },
    }, h('div', { class: 'cw-card-text' }, s.text)),
    corner,
    (why || hasActions) && h('div', { class: 'cw-fold' }, h('div', null,
      why && h('div', { class: 'cw-why' }, why), hasActions && actions)));
  }

  function editor(a) {
    const area = h('textarea', { 'data-focus-key': `edit:${a.id}`, 'aria-label': 'Your version', value: ui.editDraft, rows: '2' });
    const ok = button('Preview', { variant: 'cw-btn--primary', disabled: !ui.editDraft.trim(), 'data-action': 'edit-preview' }, Eye);
    const fit = () => { area.style.height = 'auto'; area.style.height = `${area.scrollHeight}px`; };
    area.addEventListener('input', () => { ui.editDraft = area.value; ok.disabled = !area.value.trim(); fit(); });
    area.addEventListener('keydown', (event) => { if (event.key === 'Enter' && (event.metaKey || event.ctrlKey)) { event.preventDefault(); ok.click(); } });
    ok.addEventListener('click', () => {
      const text = ui.editDraft.trim();
      if (!text) return;
      ui.editing = null;
      ui.editDraft = '';
      render();
      send({ type: 'edit', id: a.id, text });
    });
    queueMicrotask(fit);
    return h('div', { class: 'cw-edit' }, area, h('div', { class: 'cw-actions' },
      iconButton(X, 'Cancel', { onclick: () => { ui.editing = null; render(); } }), ok));
  }

  function focusEditor() {
    queueMicrotask(() => {
      const area = panel.querySelector('.cw-edit textarea');
      if (area) { area.focus(); area.setSelectionRange(area.value.length, area.value.length); }
    });
  }

  // An audience: a switch (active or not) and its name, which opens its editor.
  function audienceRow(a, active, activeIDs) {
    const open = ui.audienceOpen === a.id;
    const toggle = h('input', {
      type: 'checkbox', role: 'switch', class: 'cw-switch', checked: active, 'data-focus-key': `audience-on:${a.id}`,
      'aria-label': `Write for ${a.name}`, title: active ? 'Writing for it' : 'Not writing for it',
    });
    toggle.addEventListener('change', () => send({
      type: 'settings.save', audienceIDs: toggle.checked ? [...activeIDs, a.id] : activeIDs.filter((x) => x !== a.id),
    }));
    return h('div', { class: `cw-audience${open ? ' is-open' : ''}`, 'data-audience': a.id },
      h('div', { class: 'cw-audience-head' }, toggle,
        h('button', {
          type: 'button', class: 'cw-audience-name', 'aria-expanded': String(open), 'data-action': 'edit-audience', title: a.description,
          onclick: () => { ui.audienceOpen = open ? null : a.id; ui.audienceDraft = null; render(); },
        }, h('span', null, a.name), a.source === 'model' && h('span', { class: 'cw-ok', title: 'Defined by Gemini' }, icon(Sparkles)),
        a.source === 'site' && h('span', { class: 'cw-site-mark' }, siteMarks(a)),
        icon(ChevronRight, 'cw-chevron')),
        state.settings?.hasKey && iconButton(ScanEye, `Read as ${a.name}`, { 'data-action': 'read-as', onclick: () => readAs([a.id]) })),
      open && audienceEditor(a));
  }

  const AUDIENCE_FIELDS = [
    ['description', 'Who they are'], ['knows', 'What they know'], ['wants', 'What they want here'],
    ['tasks', 'What they came to do'], ['objections', 'Their objections'],
  ];

  function audienceEditor(a) {
    ui.audienceDraft ??= { id: a?.id, name: a?.name ?? '', ...Object.fromEntries(AUDIENCE_FIELDS.map(([f]) => [f, a?.[f] ?? ''])) };
    const draft = ui.audienceDraft;
    const key = a?.id ?? 'new';
    const name = h('input', { class: 'cw-input', 'data-focus-key': `audience-name:${key}`, value: draft.name, placeholder: 'Name', 'aria-label': 'Name' });
    name.addEventListener('input', () => { draft.name = name.value; });
    const fields = AUDIENCE_FIELDS.map(([field, label]) => {
      const area = h('textarea', { class: 'cw-textarea cw-textarea--small', rows: '2', 'data-focus-key': `audience-${field}:${key}`, value: draft[field], placeholder: label, 'aria-label': label });
      area.addEventListener('input', () => { draft[field] = area.value; });
      return h('label', { class: 'cw-field' }, h('span', { class: 'cw-field-label' }, label), area);
    });
    const save = () => {
      const audience = { ...draft };
      if (!audience.id) delete audience.id;
      send({ type: 'settings.save', audience }).then((r) => {
        if (r === FAILED) return;
        ui.audienceOpen = null;
        ui.audienceDraft = null;
        render();
      });
    };
    return h('div', { class: 'cw-audience-edit' }, name, fields,
      h('div', { class: 'cw-buttons' },
        a && iconButton(Trash2, 'Delete audience', {
          variant: 'cw-btn--danger', 'data-action': 'delete-audience',
          onclick: () => {
            ui.audienceOpen = null;
            ui.audienceDraft = null;
            send({ type: 'settings.deleteAudience', id: a.id }).then((r) => r !== FAILED && toast(`${a.name} deleted`));
          },
        }),
        h('span', { class: 'cw-grow' }),
        iconButton(X, 'Cancel', { onclick: () => { ui.audienceOpen = null; ui.audienceDraft = null; render(); } }),
        button('Save', { variant: 'cw-btn--secondary', 'data-action': 'save-audience', onclick: save })));
  }

  // --- reading as an audience ---------------------------------------------------

  const audienceOf = (id) => state.settings?.audiences?.find((a) => a.id === id) ?? null;
  const readingOf = (id) => state.readings?.find((r) => r.audienceID === id) ?? null;
  const answered = (r) => r.items.filter((x) => x.status === 'answered').length;

  // Reads the page as the audiences; the list shows each reading's chip
  // spinning, and the checklist when one was asked for opens.
  // The page can be revised once a reading answered or found something.
  function canPlan() {
    return state.status === 'ready' && ((state.readings ?? []).some((r) => r.state === 'done') || (state.annotations ?? []).some((a) => a.source === 'audience'));
  }

  // The plan view; the first time, with a key, it plans at once.
  function openPlan() {
    if (state.activeID) send({ type: 'deselect', id: state.activeID });
    ui.view = 'plan';
    ui.menu = null;
    render();
    focusLead();
    if (!state.plan && state.settings?.hasKey) send({ type: 'plan' });
  }

  function readAs(ids) {
    ui.menu = null;
    if (ui.view === 'settings') ui.view = 'list';
    render();
    return send({ type: 'read', audienceIDs: ids });
  }

  function openReading(id) {
    ui.menu = null;
    ui.reading = id;
    ui.itemOpen = null;
    if (state.activeID) send({ type: 'deselect', id: state.activeID });
    ui.view = 'reading';
    render();
    focusLead();
  }

  // The audiences of the list's strip: the active ones, then any read on this page.
  function stripAudiences() {
    const ids = [...(state.settings?.audienceIDs ?? []), ...(state.readings ?? []).map((r) => r.audienceID)];
    return [...new Set(ids)].map(audienceOf).filter(Boolean);
  }

  // The page's audience suggestion, quietly: every saved audience as its
  // avatar, the suggested ones ticked; a tap ticks or unticks one (adjust),
  // the check takes the ticked ones as the page's set, the cross keeps the
  // set in use. Nothing is applied until then.
  function suggestionRow() {
    const sug = state.page?.audienceSuggestion;
    if (sug?.state !== 'ready' || state.status !== 'ready') return null;
    const key = sug.audienceIDs.join(',');
    if (ui.suggestKey !== key) { ui.suggestKey = key; ui.suggestDraft = [...sug.audienceIDs]; }
    const all = state.settings?.audiences ?? [];
    const draft = ui.suggestDraft;
    const ordered = [...sug.audienceIDs.map(audienceOf).filter(Boolean), ...all.filter((a) => !sug.audienceIDs.includes(a.id))];
    const names = sug.audienceIDs.map((id) => audienceOf(id)?.name).filter(Boolean).join(', ');
    return h('div', { class: 'cw-suggest', role: 'group', 'aria-label': `Who reads this page? Suggested: ${names}`, title: `Suggested for this page: ${names}`, 'data-suggest': '' },
      h('span', { class: 'cw-suggest-mark', 'aria-hidden': 'true' }, icon(Sparkles)),
      ordered.map((a) => {
        const on = draft.includes(a.id);
        return h('button', {
          type: 'button', class: `cw-suggest-chip${on ? ' is-on' : ''}`, 'aria-pressed': String(on), 'data-audience': a.id,
          title: `${a.name}${on ? '' : ' · not suggested'}`, 'aria-label': a.name,
          onclick: () => { ui.suggestDraft = on ? draft.filter((x) => x !== a.id) : [...draft, a.id]; keys.main = null; render(); },
        }, h('span', { class: 'cw-avatar' }, initials(a.name)));
      }),
      iconButton(Check, 'For these readers', {
        variant: 'cw-suggest-ok', 'data-action': 'accept-audiences', disabled: !draft.length,
        onclick: () => {
          const same = draft.length === sug.audienceIDs.length && draft.every((x, i) => x === sug.audienceIDs[i]);
          send(same ? { type: 'audiences.accept' } : { type: 'settings.save', audienceIDs: ordered.map((a) => a.id).filter((x) => draft.includes(x)) });
        },
      }),
      iconButton(X, 'Not now', { 'data-action': 'dismiss-audiences', onclick: () => send({ type: 'audiences.dismiss' }) }));
  }

  // An audience's avatar: its initials; a site audience carries a tiny
  // globe (its file's URL in the tooltip), and one edited here a dot.
  function avatarOf(a, extra = '') {
    return h('span', { class: `cw-avatar${extra ? ` ${extra}` : ''}` }, initials(a.name), siteMarks(a));
  }
  function siteMarks(a) {
    if (a?.source !== 'site') return null;
    return [
      h('span', { class: 'cw-site', 'data-site': a.url ?? '', title: a.url ?? '', role: 'img', 'aria-label': `From ${a.url ?? 'the site'}` }, icon(Globe)),
      a.diverged && h('span', { class: 'cw-diverged', title: 'Edited here: differs from the site\'s file', role: 'img', 'aria-label': 'Edited here' }),
    ];
  }

  // A row of small chips, one per audience: its initials and, once read,
  // how much of its checklist the page answers. A tap opens its menu.
  function audienceStrip() {
    const list = stripAudiences();
    if (!list.length || state.status !== 'ready') return null;
    const hasKey = !!state.settings?.hasKey;
    const active = state.settings?.audienceIDs ?? [];
    const strip = h('div', { class: 'cw-strip', role: 'group', 'aria-label': 'Audiences' });
    for (const a of list) {
      const r = readingOf(a.id);
      const name = `audience:${a.id}`;
      const open = ui.menu === name;
      const status = !r ? '' : r.state === 'reading' ? 'reading' : r.state === 'failed' ? 'failed' : `${answered(r)}/${r.items.length}`;
      const title = `${a.name}${!r ? '' : r.state === 'reading' ? ' · reading the page' : r.state === 'failed' ? ` · ${r.error ?? 'failed'}` : ` · ${answered(r)} of ${r.items.length} answered · ${ago(r.at)}`}`;
      const chip = h('button', {
        type: 'button', class: `cw-strip-chip${active.includes(a.id) ? ' is-active' : ''}`, 'data-menu': name, 'data-audience': a.id,
        'data-reading': r?.state ?? '', 'aria-haspopup': 'menu', 'aria-expanded': String(open), title, 'aria-label': title,
        onclick: () => toggleMenu(name),
      }, avatarOf(a),
      r?.state === 'reading' ? icon(LoaderCircle, 'cw-spin')
        : r?.state === 'failed' ? icon(TriangleAlert)
          : r ? h('span', { class: 'cw-cover' }, status) : null);
      const item = (node, text, onclick, props = {}) => h('button', {
        type: 'button', class: 'cw-menu-item', role: 'menuitem', onclick, ...props,
      }, icon(node), text);
      strip.append(h('div', { class: 'cw-anchor', 'data-anchor': name }, chip, open && h('div', { class: 'cw-menu cw-menu--left', role: 'menu', 'aria-label': a.name },
        h('div', { class: 'cw-menu-title' }, a.name),
        item(ScanEye, r?.state === 'done' ? 'Read again' : 'Read as this reader', () => readAs([a.id]), {
          disabled: !hasKey || r?.state === 'reading', 'data-action': 'read-as',
        }),
        r && item(ListChecks, 'Checklist', () => openReading(a.id), { 'data-action': 'open-reading' }),
        item(active.includes(a.id) ? UserMinus : UserCheck, active.includes(a.id) ? 'Not for this page' : 'For this page', () => {
          ui.menu = null;
          send({ type: 'settings.save', audienceIDs: active.includes(a.id) ? active.filter((x) => x !== a.id) : [...active, a.id] });
        }, { 'data-action': 'toggle-page' }),
        item(MessageCircle, 'Talk to this reader', () => talkTo(a.id), { disabled: !hasKey, 'data-action': 'talk' }),
        item(UsersRound, 'Edit audience', () => { ui.menu = null; ui.audienceOpen = a.id; ui.audienceDraft = null; go('settings'); }, { 'data-action': 'edit-audience' }))));
    }
    // the page changed since it was read: check it; once checked, what changed
    const compared = (state.readings ?? []).some((r) => r.compared);
    if (hasKey && state.page?.changed) {
      strip.append(button('Check changes', {
        variant: 'cw-strip-check', 'data-action': 'check-changes', title: 'The page changed since it was read: read it again and compare',
        onclick: () => { ui.view = 'changes'; render(); send({ type: 'verify' }); },
      }, GitCompareArrows));
    } else if (compared) {
      strip.append(iconButton(GitCompareArrows, 'What changed', { variant: 'cw-strip-all', 'data-action': 'open-changes', onclick: () => go('changes') }));
    }
    const actives = active.filter((id) => audienceOf(id));
    if (hasKey && actives.length > 1) {
      strip.append(iconButton(ScanEye, 'Read as all active', {
        variant: 'cw-strip-all', 'data-action': 'read-all',
        disabled: actives.every((id) => readingOf(id)?.state === 'reading'),
        onclick: () => readAs(actives),
      }));
    }
    return strip;
  }

  // A finding's line in its detail: what the reader would say, by whom.
  function findingLine(a) {
    const kind = KINDS[a.finding.kind] ?? KINDS.missing;
    const who = audienceOf(a.finding.audienceID);
    return h('div', { class: 'cw-finding', 'data-kind': a.finding.kind },
      h('span', { class: 'cw-finding-mark', title: `${kind.label} · ${who?.name ?? a.audiences?.[0] ?? ''}` },
        icon(kind.icon), h('span', { class: 'cw-initials' }, initials(who?.name ?? a.audiences?.[0]))),
      h('span', { class: 'cw-finding-text' }, a.finding.explanation,
        who && h('button', {
          type: 'button', class: 'cw-finding-who', 'data-action': 'open-reading', title: 'Checklist', onclick: () => openReading(who.id),
        }, who.name)));
  }

  // The checklist: each item a line with its status. A tap unfolds why,
  // and shows an answered item's text on the page; a gap can become an
  // open item, quietly, at the line's end.
  function readingView() {
    const a = audienceOf(ui.reading);
    const r = readingOf(ui.reading);
    const view = h('div', { class: 'cw-view', 'data-view': 'reading', 'data-audience': ui.reading ?? '' });
    const body = h('div', { class: 'cw-reading' });
    view.append(body);
    if (!a) { body.append(h('p', { class: 'cw-fine' }, 'This audience was deleted.')); return view; }
    const hasKey = !!state.settings?.hasKey;
    const head = h('div', { class: 'cw-reading-head' },
      r?.state === 'done' && h('span', { class: 'cw-cover cw-cover--big', title: `${answered(r)} of ${r.items.length} answered` }, `${answered(r)}/${r.items.length}`),
      h('span', { class: 'cw-reading-at', title: r?.at ? when(r.at) : '' },
        !r ? 'Not read yet' : r.state === 'reading' ? 'Reading the page' : r.state === 'failed' ? '' : ago(r.at)),
      r?.state === 'reading' && h('span', { class: 'cw-elapsed', 'data-since': String(new Date(r.at ?? Date.now()).getTime()), 'aria-hidden': 'true' },
        `${Math.max(0, Math.round((Date.now() - new Date(r.at ?? Date.now()).getTime()) / 1000))} s`),
      h('span', { class: 'cw-grow' }),
      hasKey && iconButton(MessageCircle, `Talk to ${a.name}`, { 'data-action': 'talk', onclick: () => talkTo(a.id) }),
      hasKey && r?.state !== 'reading' && iconButton(r ? RefreshCw : ScanEye, r ? 'Read again' : `Read as ${a.name}`, {
        'data-action': 'read-as', onclick: () => readAs([a.id]),
      }));
    body.append(head);
    if (r?.state === 'failed') body.append(h('div', { class: 'cw-error', role: 'alert' }, icon(TriangleAlert), h('span', null, r.error ?? 'The reading failed.')));
    if (!r || !r.items.length) return view;

    for (const [field, label] of FIELDS) {
      const items = r.items.map((x, i) => ({ ...x, index: i })).filter((x) => x.field === field);
      if (!items.length) continue;
      body.append(h('div', { class: 'cw-label' }, label),
        h('ul', { class: 'cw-checklist', role: 'list', 'aria-label': label }, items.map((x) => h('li', null, checkItem(a, x)))));
    }
    const found = (r.findingIDs ?? []).map((id) => state.annotations?.find((x) => x.id === id)).filter(Boolean);
    if (found.length) {
      body.append(h('div', { class: 'cw-label', title: 'Where this reader gets stuck' }, 'Findings', h('span', { class: 'cw-count' }, found.length)),
        h('ul', { class: 'cw-list cw-list--flush', role: 'list', 'aria-label': 'Findings' }, found.map((f) => h('li', null, row(f)))));
    }
    return view;
  }

  function checkItem(a, x) {
    const c = COVER[x.status] ?? COVER.missing;
    const open = ui.itemOpen === x.index;
    const linked = x.annotationID && state.annotations?.find((y) => y.id === x.annotationID);
    const line = h('button', {
      type: 'button', class: 'cw-check-line', 'aria-expanded': String(open), 'data-action': 'check-item',
      title: x.status === 'answered' && x.anchor ? 'Show the answer on the page' : c.label,
      onclick: () => {
        ui.itemOpen = open ? null : x.index;
        render();
        if (!open && x.anchor) send({ type: 'reading.show', audienceID: a.id, index: x.index });
      },
    }, h('span', { class: 'cw-check-glyph', role: 'img', 'aria-label': c.label }, icon(c.icon)), h('span', { class: 'cw-check-text' }, displayItem(x.text)),
    PAGE_KINDS[x.kind] && h('span', { class: 'cw-need-kind', 'data-kind': x.kind, role: 'img', 'aria-label': PAGE_KINDS[x.kind].label, title: `${x.needID ? `${x.needID} · ` : ''}${PAGE_KINDS[x.kind].label}` }, icon(PAGE_KINDS[x.kind].icon)));
    const action = x.status === 'answered' ? null : linked
      ? iconButton(Link2, 'Open item', { variant: 'cw-check-act is-linked', 'data-action': 'open-gap', onclick: () => send({ type: 'select', id: linked.id }) })
      : iconButton(Plus, 'Make it an open item', {
        variant: 'cw-check-act', 'data-action': 'add-gap',
        onclick: () => send({ type: 'reading.open', audienceID: a.id, index: x.index }).then((id) => { if (id !== FAILED) toast('Open item added'); }),
      });
    return h('div', { class: `cw-check-item${open ? ' is-open' : ''}`, 'data-status': x.status, 'data-index': x.index },
      line, action, h('div', { class: 'cw-fold' }, h('div', null, x.explanation && h('div', { class: 'cw-why' }, x.explanation))));
  }

  // The plan of the page: one line per item, its action as a glyph, where
  // it goes, the needs it serves as tiny avatars; a tap unfolds its copy,
  // why, and how to check it. Accept and reject at the line's end; a need
  // placed elsewhere carries a split glyph whose tap says why.
  function planView() {
    const p = state.plan;
    const view = h('div', { class: 'cw-view', 'data-view': 'plan' });
    const body = h('div', { class: 'cw-plan' });
    view.append(body);
    const hasKey = !!state.settings?.hasKey;
    const planning = p?.state === 'planning';
    const all = [...(p?.items ?? []), ...(p?.newPages ?? [])];
    const open = all.filter((x) => !x.decision);
    const since = planning ? new Date(p.at ?? Date.now()).getTime() : 0;
    body.append(h('div', { class: 'cw-reading-head' },
      planning ? [icon(LoaderCircle, 'cw-spin'), h('span', null, 'Planning'), h('span', { class: 'cw-elapsed', 'data-since': String(since), 'aria-hidden': 'true' }, `${Math.max(0, Math.round((Date.now() - since) / 1000))} s`)]
        : p ? [h('span', { class: 'cw-cover cw-cover--big', title: `${all.length - open.length} of ${all.length} decided` }, `${all.length - open.length}/${all.length}`),
          h('span', { class: 'cw-reading-at', title: p.at ? when(p.at) : '' }, p.at ? ago(p.at) : ''),
          p.sitePages > 0 && h('span', { class: 'cw-plan-site', title: `Placed across ${p.sitePages} pages of the site` }, icon(Globe), p.sitePages)]
          : h('span', null, hasKey ? '' : 'Add a Gemini key to plan'),
      h('span', { class: 'cw-grow' }),
      p && !planning && open.length > 1 && iconButton(CheckCheck, 'Accept all', { variant: 'cw-plan-all', 'data-action': 'plan-accept-all', onclick: () => send({ type: 'plan.acceptAll' }) }),
      hasKey && !planning && iconButton(p ? RefreshCw : WandSparkles, p ? 'Plan again' : 'Plan the page', { 'data-action': 'plan-again', onclick: () => send({ type: 'plan' }) })));
    if (p?.state === 'failed') body.append(h('div', { class: 'cw-error', role: 'alert' }, icon(TriangleAlert), h('span', null, p.error ?? 'The plan failed.')));
    if (!p?.items?.length && !p?.newPages?.length) {
      if (planning) body.append(h('div', { class: 'cw-skeleton', role: 'status', 'aria-label': 'Planning' }, h('i', { style: 'width:80%' }), h('i', { style: 'width:64%' }), h('i', { style: 'width:72%' })));
      return view;
    }
    body.append(h('ul', { class: 'cw-plan-list', role: 'list', 'aria-label': 'Plan' }, p.items.map((x) => h('li', null, planItem(x)))));
    if (p.newPages.length) {
      body.append(h('div', { class: 'cw-label', title: 'Pages the site lacks' }, icon(FilePlus), h('span', { class: 'cw-count' }, p.newPages.length)),
        h('ul', { class: 'cw-plan-list', role: 'list', 'aria-label': 'New pages' }, p.newPages.map((x) => h('li', null, planItem({ ...x, action: 'new', target: 'new', text: x.outline.join(' · '), original: x.title, isPage: true })))));
    }
    return view;
  }

  // The needs of an item as tiny avatars, one per audience: its initials,
  // with a count when it has several needs here ("TL×2"); the ids in the tooltip.
  function needChips(needs) {
    const groups = new Map();
    for (const needID of needs ?? []) {
      const siteID = String(needID).split('.')[0];
      if (!groups.has(siteID)) groups.set(siteID, []);
      groups.get(siteID).push(needID);
    }
    return [...groups].map(([siteID, ids]) => {
      const a = (state.settings?.audiences ?? []).find((x) => x.siteID === siteID || x.id === siteID);
      return h('span', { class: 'cw-need', title: ids.join('\n'), 'data-need': ids.join(' ') }, initials(a?.name ?? siteID),
        ids.length > 1 && h('span', { class: 'cw-need-n' }, `×${ids.length}`));
    });
  }

  function planItem(x) {
    const act = ACTIONS[x.action] ?? ACTIONS.rewrite;
    const open = ui.planOpen === x.id;
    const why = ui.whyOpen === x.id;
    const made = x.annotationID && state.annotations?.find((a) => a.id === x.annotationID);
    const where = x.target === 'here' ? null : x.target === 'new' ? (x.isPage ? PAGE_KINDS[x.kind]?.label.split(':')[0] : x.where ?? 'new') : pathOf(x.target);
    const line = h('button', {
      type: 'button', class: 'cw-plan-line', 'aria-expanded': String(open), 'data-action': 'plan-item',
      title: `${act.label}${where ? ` · ${where}` : ''}`,
      onclick: () => { ui.planOpen = open ? null : x.id; render(); },
    },
    h('span', { class: 'cw-plan-glyph', role: 'img', 'aria-label': act.label }, icon(act.icon)),
    h('span', { class: 'cw-plan-text' }, x.original ?? x.text),
    h('span', { class: 'cw-plan-meta' },
      where && h('span', { class: 'cw-plan-target', 'data-target': x.target }, where),
      needChips(x.needs)));
    const acts = h('span', { class: 'cw-plan-acts' },
      x.conflict && iconButton(Split, 'Why it goes there', {
        variant: `cw-plan-split${why ? ' is-on' : ''}`, 'data-action': 'plan-why', 'aria-pressed': String(why),
        onclick: () => { ui.whyOpen = why ? null : x.id; render(); },
      }),
      !x.decision && iconButton(Check, 'Accept', { variant: 'cw-plan-accept', 'data-action': 'plan-accept', onclick: () => send({ type: 'plan.accept', id: x.id }) }),
      !x.decision && iconButton(X, 'Reject', { variant: 'cw-plan-reject', 'data-action': 'plan-reject', onclick: () => send({ type: 'plan.reject', id: x.id }) }),
      made && iconButton(ArrowRight, 'Open it', { variant: 'cw-plan-open', 'data-action': 'plan-open', onclick: () => send({ type: 'select', id: made.id }) }),
      x.decision === 'accepted' && !made && h('span', { class: 'cw-plan-done', role: 'img', 'aria-label': 'Accepted', title: 'Accepted' }, icon(Check)));
    const fold = h('div', { class: 'cw-fold' }, h('div', null,
      x.original && x.text && !x.isPage && h('div', { class: 'cw-plan-copy' }, x.text),
      x.isPage && x.outline?.length > 0 && h('ol', { class: 'cw-plan-outline' }, x.outline.map((o) => h('li', null, o))),
      x.targetText && h('div', { class: 'cw-plan-there', title: `For ${where}` }, icon(MoveRight), h('span', null, x.targetText)),
      x.reason && !why && h('div', { class: 'cw-why' }, x.reason),
      x.criteria?.length > 0 && h('ul', { class: 'cw-plan-criteria', 'aria-label': 'Acceptance criteria' }, x.criteria.map((c) => h('li', { title: c.needID ?? '' }, icon(CircleCheck), h('span', null, c.text))))));
    return h('div', {
      class: `cw-plan-item${open ? ' is-open' : ''}`, 'data-id': x.id, 'data-plan-action': x.action, 'data-decision': x.decision ?? '',
      ...(x.routed ? { 'data-routed': '' } : {}),
    }, line, acts, why && h('div', { class: 'cw-plan-reason', role: 'note' }, icon(Split), h('span', null, x.conflict)), fold);
  }

  // --- the site view ----------------------------------------------------------

  // A page of the site as a column's label: the home page a house, any other
  // the last part of its path; the title and path in the tooltip.
  const pageLabel = (p) => (p.path === '/' ? icon(House) : String(p.path).replace(/\/$/, '').split('/').pop());
  const pageByURL = (url) => state.site?.pages?.find((p) => p.url === url) ?? null;
  const shortNeed = (id) => String(id).split('.').slice(1).join('.') || id;
  const since = (at) => `${Math.max(0, Math.round((Date.now() - new Date(at ?? Date.now()).getTime()) / 1000))} s`;

  // Reads the site: the ticked pages, or every page when none is ticked.
  function readSite() {
    const urls = [...ui.sitePick];
    ui.sitePick = [];
    ui.siteCell = null;
    render();
    return send({ type: 'site.read', ...(urls.length ? { urls } : {}) });
  }

  // Every need of the site's audiences against the pages: one small grid
  // per audience, its pages as columns; a cell is the status of that page's
  // latest reading as the audience (answered, partly, not; a dim dot: never
  // read), an arrow where an accepted plan sends the need. A tap on a cell
  // unfolds why, with the page to open; a tap on a column ticks it to read.
  function siteView() {
    const site = state.site ?? { state: 'none', pages: [], audiences: [] };
    const view = h('div', { class: 'cw-view', 'data-view': 'site' });
    const body = h('div', { class: 'cw-site-view' });
    view.append(body);
    const hasKey = !!state.settings?.hasKey;
    const reading = site.state === 'reading';
    const p = site.progress;
    const picked = ui.sitePick.length;
    body.append(h('div', { class: 'cw-reading-head' },
      reading ? [icon(LoaderCircle, 'cw-spin'), h('span', { class: 'cw-cover cw-cover--big', title: `${p.done} of ${p.total} read` }, `${p.done}/${p.total}`),
        h('span', { class: 'cw-elapsed', 'data-since': String(new Date(site.started ?? Date.now()).getTime()), 'aria-hidden': 'true' }, '')]
        : h('span', { class: 'cw-reading-at', title: site.at ? when(site.at) : '' },
          site.state === 'cancelled' ? 'Stopped' : p ? `${p.done - p.failed}/${p.total} read` : `${site.pages.filter((x) => x.read).length}/${site.pages.length} pages read`),
      site.failures?.length > 0 && h('span', {
        class: 'cw-site-failed', role: 'img', 'aria-label': `${site.failures.length} failed`,
        title: site.failures.map((f) => `${pathOf(f.page)}${f.audienceID ? ` (${audienceOf(f.audienceID)?.name ?? f.audienceID})` : ''}: ${f.error}`).join('\n'),
      }, icon(TriangleAlert), site.failures.length),
      h('span', { class: 'cw-grow' }),
      reading && iconButton(X, 'Stop reading the site', { 'data-action': 'site-cancel', onclick: () => send({ type: 'site.cancel' }) }),
      !reading && hasKey && button(picked ? `Read ${picked}` : 'Read the site', {
        variant: 'cw-site-read', 'data-action': 'site-read', title: picked ? `Read the ${picked} ticked page${picked > 1 ? 's' : ''} as their audiences` : 'Read every page as its audiences', onclick: readSite,
      }, ScanEye)));
    if (site.error) body.append(h('p', { class: 'cw-fine' }, site.error));
    for (const a of site.audiences ?? []) {
      if (!a.needs.length) continue;
      const who = audienceOf(a.id) ?? { name: a.name };
      // the pages read first, so what is known sits together; each group in the site map's order
      const cols = a.pages.map(pageByURL).filter(Boolean).sort((x, y) => Number(y.read) - Number(x.read));
      const table = h('table', { class: 'cw-grid', 'aria-label': a.name });
      table.append(h('thead', null, h('tr', null,
        h('th', { class: 'cw-grid-corner', scope: 'col' }, h('span', { class: 'cw-cover', title: `${a.answered} of ${a.needs.length} needs answered on some page` }, `${a.answered}/${a.needs.length}`)),
        cols.map((c) => {
          const on = ui.sitePick.includes(c.url);
          const busy = site.running?.includes(c.url);
          return h('th', { scope: 'col', class: `${c.here ? 'is-here' : ''}${c.read ? '' : ' is-unread'}` }, h('button', {
            type: 'button', class: `cw-grid-col${on ? ' is-on' : ''}${busy ? ' is-busy' : ''}`, 'data-url': c.url, 'aria-pressed': String(on),
            title: `${c.title} · ${c.path}${c.read ? ` · read ${ago(c.at)}` : ' · not read'}${on ? ' · ticked to read' : ''}`,
            'aria-label': c.title, disabled: reading,
            onclick: () => { ui.sitePick = on ? ui.sitePick.filter((u) => u !== c.url) : [...ui.sitePick, c.url]; keys.main = null; render(); },
          }, h('span', { class: 'cw-grid-label' }, pageLabel(c))));
        }),
        h('th', { class: 'cw-grid-elsewhere', scope: 'col', 'aria-label': 'Planned elsewhere' }))));
      const rows = h('tbody');
      for (const n of a.needs) {
        const open = ui.siteCell?.startsWith(`${a.id}|${n.id}|`) ? ui.siteCell.split('|')[2] : null;
        const routed = new Set(n.routes.map((r) => r.url));
        const elsewhere = [...n.routes.filter((r) => r.url === 'new' || !a.pages.includes(r.url)), ...n.newPages.map((x) => ({ url: 'new', title: x.title, page: true }))];
        rows.append(h('tr', { 'data-need': n.id, class: open ? 'is-open' : '' },
          h('th', { scope: 'row', class: 'cw-grid-need', title: `${n.id}\n${n.text}` }, shortNeed(n.id)),
          cols.map((col0) => n.cells.find((c) => c.url === col0.url)).filter(Boolean).map((c) => {
            const col = pageByURL(c.url);
            const st = c.status ? COVER[c.status] : null;
            const route = routed.has(c.url) && c.status !== 'answered';
            const title = `${col?.title ?? pathOf(c.url)} · ${st ? st.label : 'not read'}${c.explanation ? `: ${c.explanation}` : ''}${route ? ' · planned here' : ''}`;
            return h('td', null, h('button', {
              type: 'button', class: `cw-cell${open === c.url ? ' is-open' : ''}`, 'data-status': c.status ?? 'unknown', 'data-url': c.url,
              ...(route ? { 'data-route': '' } : {}), title, 'aria-label': title, 'aria-expanded': String(open === c.url),
              onclick: () => { ui.siteCell = open === c.url ? null : `${a.id}|${n.id}|${c.url}`; keys.main = null; render(); },
            }, st ? icon(st.icon) : h('span', { class: 'cw-dot' }), route && h('span', { class: 'cw-cell-route' }, icon(MoveRight))));
          }),
          h('td', { class: 'cw-grid-elsewhere' }, elsewhere.length > 0 && h('span', {
            class: 'cw-grid-planned', title: elsewhere.map((r) => `${r.page ? 'New page' : 'Planned'}: ${r.title}`).join('\n'), role: 'img', 'aria-label': 'Planned elsewhere',
          }, icon(elsewhere.some((r) => r.url === 'new') ? FilePlus : MoveRight), elsewhere.length > 1 && h('span', { class: 'cw-need-n' }, `×${elsewhere.length}`)))));
        if (open) {
          const c = n.cells.find((x) => x.url === open);
          const col = pageByURL(open);
          rows.append(h('tr', { class: 'cw-grid-fold' }, h('td', { colspan: String(n.cells.length + 2) }, h('div', { class: 'cw-grid-why' },
            h('div', { class: 'cw-grid-why-head' },
              h('span', { class: 'cw-check-glyph', role: 'img', 'aria-label': c?.status ? COVER[c.status].label : 'Not read' }, c?.status ? icon(COVER[c.status].icon) : h('span', { class: 'cw-dot' })),
              h('span', { class: 'cw-grid-why-page' }, col?.title ?? pathOf(open)),
              !col?.here && iconButton(ArrowUpRight, `Open ${col?.title ?? 'the page'}`, { 'data-action': 'site-open', onclick: () => send({ type: 'site.open', url: open }) })),
            h('div', { class: 'cw-check-text' }, displayItem(n.text)),
            c?.explanation && h('div', { class: 'cw-why' }, c.explanation),
            !c?.status && h('div', { class: 'cw-why' }, 'Not read as this audience yet.')))));
        }
      }
      table.append(rows);
      body.append(h('section', { class: 'cw-grid-block', 'data-audience': a.id },
        h('div', { class: 'cw-grid-title', title: who.name }, avatarOf(who), h('span', null, who.name)),
        h('div', { class: 'cw-grid-scroll' }, table)));
    }
    if (!(site.audiences ?? []).some((a) => a.needs.length)) body.append(h('p', { class: 'cw-fine' }, 'No page of this site names an audience yet.'));
    return view;
  }

  // --- what changed -------------------------------------------------------------

  // Since the page changed: each audience's answered count before and after
  // (regressions first), what fell and what rose, then the page's criteria,
  // met or not.
  function changesView() {
    const view = h('div', { class: 'cw-view', 'data-view': 'changes' });
    const body = h('div', { class: 'cw-changes' });
    view.append(body);
    const checking = state.site?.state === 'reading';
    const compared = (state.readings ?? []).filter((r) => r.compared)
      .sort((x, y) => y.compared.regressed.length - x.compared.regressed.length);
    const reading = (state.readings ?? []).some((r) => r.state === 'reading');
    body.append(h('div', { class: 'cw-reading-head' },
      checking || reading ? [icon(LoaderCircle, 'cw-spin'), h('span', null, 'Checking'), h('span', { class: 'cw-elapsed', 'data-since': String(Date.now()), 'aria-hidden': 'true' }, '0 s')]
        : h('span', { class: 'cw-reading-at', title: compared[0] ? `Against the reading of ${when(compared[0].compared.before.at)}` : '' }, compared[0] ? ago(compared[0].compared.before.at) : ''),
      h('span', { class: 'cw-grow' }),
      !checking && state.settings?.hasKey && iconButton(RefreshCw, 'Check again', { 'data-action': 'verify', onclick: () => send({ type: 'verify' }) })));
    for (const r of compared) {
      const a = audienceOf(r.audienceID);
      if (!a) continue;
      const { before, after, improved, regressed, unchanged } = r.compared;
      const up = after.answered - before.answered;
      body.append(h('div', { class: 'cw-change', 'data-audience': a.id, 'data-trend': up > 0 ? 'up' : up < 0 ? 'down' : 'same' },
        h('div', { class: 'cw-change-head', title: a.name }, avatarOf(a),
          h('span', { class: 'cw-change-count' }, `${before.answered}/${before.total}`, icon(MoveRight), h('b', null, `${after.answered}/${after.total}`))),
        h('ul', { class: 'cw-change-list', role: 'list' },
          regressed.map((x) => h('li', { class: 'is-down', title: `${x.needID ?? ''} ${COVER[x.from].label} → ${COVER[x.to].label}`.trim() }, icon(ArrowDown), h('span', null, displayItem(x.text)))),
          improved.map((x) => h('li', { class: 'is-up', title: `${x.needID ?? ''} ${COVER[x.from].label} → ${COVER[x.to].label}`.trim() }, icon(CircleCheck), h('span', null, displayItem(x.text))))),
        unchanged > 0 && h('div', { class: 'cw-fine', title: 'Unchanged' }, `${unchanged} unchanged`)));
    }
    const crit = state.criteria;
    if (crit?.items?.length) {
      const met = crit.items.filter((c) => c.met === true).length;
      body.append(h('div', { class: 'cw-label', title: crit.at ? `Checked ${ago(crit.at)}` : 'Not checked yet' }, icon(ListChecks), h('span', { class: 'cw-count' }, `${met}/${crit.items.length}`)),
        h('ul', { class: 'cw-criteria', role: 'list', 'aria-label': 'Acceptance criteria' }, crit.items.map((c) => {
          const open = ui.criterionOpen === c.id;
          const glyph = c.met === true ? CircleCheck : c.met === false ? CircleX : Circle;
          const label = c.met === true ? 'Met' : c.met === false ? 'Not met' : 'Not checked';
          return h('li', { class: `cw-criterion${open ? ' is-open' : ''}`, 'data-met': String(c.met) }, h('button', {
            type: 'button', class: 'cw-check-line', 'aria-expanded': String(open), title: `${label}${c.needID ? ` · ${c.needID}` : ''}`,
            onclick: () => { ui.criterionOpen = open ? null : c.id; render(); },
          }, h('span', { class: 'cw-check-glyph', role: 'img', 'aria-label': label }, icon(glyph)), h('span', { class: 'cw-check-text' }, c.text)),
          open && h('div', { class: 'cw-why' }, c.quote ? `“${c.quote}”` : label));
        })));
    }
    if (!compared.length && !crit?.items?.length && !checking && !reading) body.append(h('p', { class: 'cw-fine' }, 'Nothing to compare yet.'));
    return view;
  }

  function settingsView() {
    const s = state.settings ?? {};
    const busy = state.maintenance?.state === 'busy';
    const hasKey = !!s.hasKey;
    const view = h('div', { class: 'cw-view', 'data-view': 'settings' });
    const body = h('div', { class: 'cw-settings' });
    view.append(body);
    // what the open page declares itself, one quiet word
    const kind = PAGE_KINDS[state.page?.kind];
    if (kind) body.append(h('div', { class: 'cw-page-kind', 'data-kind': state.page.kind, title: `This page: ${kind.label}` }, icon(kind.icon), state.page.kind));

    // the key
    const key = h('input', {
      type: ui.showKey ? 'text' : 'password', class: 'cw-key', id: 'cw-key', 'data-focus-key': 'key',
      autocomplete: 'off', spellcheck: 'false', value: ui.keyDraft,
      placeholder: hasKey ? 'Paste a new key to replace it' : 'Paste your key',
    });
    const remember = h('input', { type: 'checkbox', checked: !!s.rememberKey, 'data-focus-key': 'remember' });
    const save = button('Save', { variant: 'cw-btn--primary', hidden: !ui.keyDraft.trim(), 'data-action': 'save-key' });
    key.addEventListener('input', () => { ui.keyDraft = key.value; save.hidden = !key.value.trim(); });
    key.addEventListener('keydown', (event) => { if (event.key === 'Enter') { event.preventDefault(); save.click(); } });
    remember.addEventListener('change', () => { if (hasKey && !ui.keyDraft.trim()) send({ type: 'settings.save', rememberKey: remember.checked }); });
    save.addEventListener('click', () => {
      const apiKey = ui.keyDraft.trim();
      if (!apiKey) return;
      ui.keyDraft = '';
      ui.showKey = false;
      render();
      send({ type: 'settings.save', apiKey, rememberKey: remember.checked }).then((r) => {
        if (r !== FAILED) { toast('Key saved'); return; }
        if (!ui.keyDraft) { ui.keyDraft = apiKey; render(); }  // refused: the key stays to fix
      });
    });
    body.append(h('div', { class: 'cw-group' },
      h('label', { class: 'cw-label', for: 'cw-key' }, 'Gemini key',
        hasKey && h('span', { class: 'cw-ok', title: 'Saved' }, icon(Check), h('span', { class: 'cw-sr' }, 'saved'))),
      h('div', { class: 'cw-control' }, key,
        iconButton(ui.showKey ? EyeOff : Eye, ui.showKey ? 'Hide key' : 'Show key', {
          'aria-pressed': String(ui.showKey), 'data-focus-key': 'show-key', 'data-action': 'show-key',
          onclick: () => { ui.showKey = !ui.showKey; render(); },
        })),
      h('label', { class: 'cw-check' }, remember, 'Remember on this device'),
      h('p', { class: 'cw-fine' }, 'Kept in this browser, sent only to Google. ',
        h('a', { href: KEY_URL, target: '_blank', rel: 'noopener noreferrer', 'data-action': 'get-key' }, 'Get a key')),
      h('div', { class: 'cw-buttons' }, save, h('span', { class: 'cw-grow' }),
        hasKey && button('Forget', {
          variant: 'cw-btn--danger', 'data-action': 'forget-key', title: 'Forget the key on this device',
          onclick: () => send({ type: 'settings.forgetKey' }).then((r) => r !== FAILED && toast('Key forgotten')),
        }, Trash2))));

    // the model
    const models = s.models ?? [];
    const select = h('select', { id: 'cw-model', 'data-focus-key': 'model' },
      models.map((m) => h('option', { value: m.id, selected: m.id === s.model }, m.label ?? m.id)));
    if (s.model && !models.some((m) => m.id === s.model)) select.prepend(h('option', { value: s.model, selected: true }, s.model));
    select.addEventListener('change', () => send({ type: 'settings.save', model: select.value }));
    body.append(h('div', { class: 'cw-group' },
      h('label', { class: 'cw-label', for: 'cw-model' }, 'Model'),
      h('div', { class: 'cw-split' },
        h('div', { class: 'cw-control' }, select, icon(ChevronDown, 'cw-caret')),
        iconButton(RefreshCw, 'Refresh models', {
          'data-action': 'refresh-models', disabled: !hasKey || ui.refreshing, spin: ui.refreshing,
          onclick: () => {
            ui.refreshing = true;
            render();
            send({ type: 'models.refresh' }).finally(() => { ui.refreshing = false; render(); });
          },
        }))));
    // the answers: how long, and the tools Google runs for them
    const segmented = (id, label, title, options, current, field) => h('div', { class: 'cw-group' },
      h('span', { class: 'cw-label', id }, label),
      h('div', { class: 'cw-scope', role: 'group', 'aria-labelledby': id, title },
        options.map(([value, text]) => h('button', {
          type: 'button', 'aria-pressed': String(current === value), [`data-${field}`]: value,
          onclick: () => { if (current !== value) send({ type: 'settings.save', [field]: value }); },
        }, text))));
    body.append(segmented('cw-length', 'Answers', 'How long Gemini\'s answers are; the rewrites follow the voice', LENGTHS, s.length ?? 'short', 'length'));
    const tools = s.tools ?? {};
    body.append(h('div', { class: 'cw-group cw-tools-group', role: 'group', 'aria-label': 'Tools' }, TOOLS.map(([name, text, title]) => {
      const toggle = h('input', { type: 'checkbox', role: 'switch', class: 'cw-switch', checked: !!tools[name], 'data-tool': name, 'data-focus-key': `tool:${name}` });
      toggle.addEventListener('change', () => send({ type: 'settings.save', tools: { [name]: toggle.checked } }));
      return h('label', { class: 'cw-switch-row', title }, toggle, h('span', null, text));
    })));
    body.append(h('div', { class: 'cw-group' },
      h('span', { class: 'cw-label', id: 'cw-thinking' }, 'Thinking'),
      h('div', { class: 'cw-scope cw-thinking', role: 'group', 'aria-labelledby': 'cw-thinking', title: 'How long Gemini thinks before it answers' },
        THINKING.map(([value, text]) => h('button', {
          type: 'button', 'aria-pressed': String((s.thinking ?? 'high') === value), 'data-thinking': value,
          onclick: () => { if (s.thinking !== value) send({ type: 'settings.save', thinking: value }); },
        }, text)))));

    // the voice: how to write
    const voice = s.voice ?? { instructions: '', custom: false };
    // the draft follows the saved voice whenever that changes
    if (ui.voiceDraft?.base !== voice.instructions) ui.voiceDraft = { base: voice.instructions, text: voice.instructions };
    const voiceArea = h('textarea', {
      class: 'cw-textarea', id: 'cw-voice', 'data-focus-key': 'voice', rows: '8', value: ui.voiceDraft.text, placeholder: 'How Gemini writes for this site',
    });
    const saveVoice = button('Save', { variant: 'cw-btn--secondary', 'data-action': 'save-voice', hidden: ui.voiceDraft.text === voice.instructions });
    voiceArea.addEventListener('input', () => { ui.voiceDraft.text = voiceArea.value; saveVoice.hidden = voiceArea.value === voice.instructions; });
    saveVoice.addEventListener('click', () => {
      const text = voiceArea.value;
      send({ type: 'settings.save', voice: text }).then((r) => r !== FAILED && toast('Voice saved'));
    });
    // a page that links its voice is written in it; this one is for pages that link none
    const pageVoice = voice.page
      ? h('p', { class: 'cw-hint', 'data-testid': 'page-voice' },
        'This page links its voice, ', h('a', { href: voice.page.url, target: '_blank', rel: 'noopener' }, voice.page.name),
        ': Gemini writes in it here. The voice below is for pages that link none.')
      : null;
    body.append(h('div', { class: 'cw-group' },
      h('label', { class: 'cw-label', for: 'cw-voice', title: 'How to write' }, 'Voice'),
      pageVoice,
      voiceArea,
      h('div', { class: 'cw-buttons' },
        voice.custom && button('Default', {
          'data-action': 'reset-voice', title: 'The website\'s voice again',
          onclick: () => send({ type: 'settings.save', voice: '' }),
        }, RotateCcw),
        h('span', { class: 'cw-grow' }), saveVoice)));

    // the audiences: who reads
    const audiences = s.audiences ?? [];
    const activeIDs = s.audienceIDs ?? [];
    const list = h('ul', { class: 'cw-audiences', role: 'list' });
    for (const a of audiences) list.append(h('li', null, audienceRow(a, activeIDs.includes(a.id), activeIDs)));
    if (ui.audienceOpen === 'new') list.append(h('li', null, audienceEditor(null)));
    body.append(h('div', { class: 'cw-group' },
      h('div', { class: 'cw-label', title: 'Who reads' }, 'Audiences', h('span', { class: 'cw-grow' }),
        ui.audienceOpen !== 'new' && iconButton(Plus, 'Add an audience', {
          'data-action': 'add-audience', onclick: () => { ui.audienceOpen = 'new'; ui.audienceDraft = null; render(); },
        })),
      audiences.length || ui.audienceOpen === 'new' ? list : h('p', { class: 'cw-fine' }, 'Ask the page chat who the page is for.')));
    const catalog = s.voiceCatalog ?? [];
    body.append(h('div', { class: 'cw-group' },
      button('Refresh voices and audiences', {
        'data-action': 'refresh-catalogs', disabled: busy,
        'aria-busy': busy && state.maintenance.operation === 'refresh' ? 'true' : 'false',
        onclick: () => send({ type: 'catalog.refresh' }).then((r) => r !== FAILED && toast('Voices and audiences refreshed')),
      }, RefreshCw),
      catalog.length ? h('ul', { class: 'cw-audiences', role: 'list', 'aria-label': 'Voices from this site' },
        catalog.map((item) => h('li', null, h('a', { href: item.url, target: '_blank', rel: 'noopener' }, item.name)))) : null));
    body.append(h('div', { class: 'cw-group' },
      ui.confirmClear
        ? h('div', { class: 'cw-group' },
          h('p', { class: 'cw-hint' }, 'Delete suggestions, notes, conversations, readings and plans for every page on this device? Kept and previewed changes will be removed. Your key, settings and saved audiences stay.'),
          h('div', { class: 'cw-buttons' },
            button('Cancel', { onclick: () => { ui.confirmClear = false; render(); } }),
            button('Delete review work', {
              'data-action': 'confirm-clear-review', variant: 'cw-btn--danger', disabled: busy,
              onclick: () => {
                ui.confirmClear = false;
                render();
                send({ type: 'review.clear' }).then((r) => r !== FAILED && toast('Review work cleared'));
              },
            }, Trash2)))
        : button('Clear all suggestions', {
          'data-action': 'clear-review', disabled: busy,
          'aria-busy': busy && state.maintenance.operation === 'clear' ? 'true' : 'false',
          onclick: () => { ui.confirmClear = true; render(); },
        }, Trash2)));
    return view;
  }

  function selectionBanner() {
    if (!state.selection || ui.view === 'settings' || state.status !== 'ready') return null;
    if (state.selection.fits === false) {
      // too much for one annotation: say what fits, then fade
      return h('div', { class: 'cw-banner cw-banner--hint', 'data-banner': 'refused', role: 'status' },
        icon(MousePointerClick), h('span', null, 'Select one sentence, heading or paragraph.'));
    }
    return h('div', { class: 'cw-banner', 'data-banner': 'selection', title: 'Selected on the page' },
      h('div', { class: 'cw-banner-quote' }, state.selection.text),
      button('Annotate', {
        variant: 'cw-btn--primary', 'data-action': 'annotate',
        onclick: () => { if (ui.view === 'chat') ui.view = 'list'; annotate(); },
      }, MessageSquare));
  }

  // --- render -------------------------------------------------------------------

  function place() {
    if (ui.view === 'settings') return 'settings';
    const a = activeAnnotation();
    return a ? `detail:${a.id}` : ui.view === 'reading' ? `reading:${ui.reading}` : ui.view;
  }

  function count() {
    const a = activeAnnotation();
    if (a) return (a.messages?.length ?? 0) + (a.suggestions?.length ?? 0) + (a.state === 'asking' || a.state === 'transcribing' ? 1 : 0);
    if (ui.view === 'chat') return (state.chat?.messages?.length ?? 0) + (state.chat?.busy ? 1 : 0);
    return 0;
  }

  function mainKey() {
    if (ui.view === 'settings') return JSON.stringify(['settings', state.settings, state.maintenance, ui.showKey, ui.refreshing, ui.audienceOpen, ui.confirmClear]);
    const a = activeAnnotation();
    if (a) return JSON.stringify(['detail', a, ui.editing === a.id, state.settings?.hasKey, state.recording, state.settings?.audiences, state.settings?.audienceIDs]);
    if (ui.view === 'chat') return JSON.stringify(['chat', state.chat, state.settings?.hasKey, state.annotations?.map((x) => [x.id, x.state, x.chosenID]), state.recording, state.settings?.audiences, state.settings?.audienceIDs]);
    if (ui.view === 'plan') return JSON.stringify(['plan', state.plan, ui.planOpen, ui.whyOpen, state.annotations?.map((x) => [x.id, x.state]), state.settings?.audiences, state.settings?.hasKey]);
    if (ui.view === 'site') return JSON.stringify(['site', state.site, ui.siteCell, ui.sitePick, state.settings?.audiences, state.settings?.hasKey]);
    if (ui.view === 'changes') return JSON.stringify(['changes', state.readings, state.criteria, state.site?.state, ui.criterionOpen, state.settings?.audiences, state.settings?.hasKey]);
    if (ui.view === 'reading') return JSON.stringify(['reading', ui.reading, ui.itemOpen, state.readings, state.annotations, state.settings?.audiences, state.settings?.hasKey]);
    return JSON.stringify(['list', state.status, state.error, state.annotations, state.settings?.hasKey, ui.showDone, state.picking, state.page?.changed,
      state.readings?.map((r) => [r.audienceID, r.state, r.at, r.items.map((x) => x.status)]), state.settings?.audiences, state.settings?.audienceIDs,
      ui.menu?.startsWith('audience:') ? ui.menu : null, state.page?.audienceSuggestion, ui.suggestDraft]);
  }

  function renderMain() {
    const key = mainKey();
    if (keys.main === key) return;
    keys.main = key;

    // keep focus, caret and scroll across the rebuild
    const active = focused();
    const inMain = !!active && active !== main && main.contains(active);
    const focusKey = inMain ? active.getAttribute('data-focus-key') : null;
    const caret = focusKey && typeof active.selectionStart === 'number' ? [active.selectionStart, active.selectionEnd] : null;
    const scroll = main.scrollTop;
    const nearBottom = main.scrollHeight - main.scrollTop - main.clientHeight < 80;

    const a = activeAnnotation();
    if (ui.editing && ui.editing !== a?.id) ui.editing = null;
    const view = ui.view === 'settings' ? settingsView() : a ? detailView(a) : ui.view === 'chat' ? chatView() : ui.view === 'reading' ? readingView() : ui.view === 'plan' ? planView() : ui.view === 'site' ? siteView() : ui.view === 'changes' ? changesView() : listView();
    const where = place();
    if (where !== lastPlace) view.classList.add('is-new');
    main.replaceChildren(view);

    const again = focusKey && main.querySelector(`[data-focus-key="${CSS.escape(focusKey)}"]`);
    if (again) {
      again.focus({ preventScroll: true });
      if (caret) try { again.setSelectionRange(caret[0], caret[1]); } catch { /* not a text field */ }
    } else if (inMain) {
      main.focus({ preventScroll: true });  // what had focus is gone: keep focus in the panel
    }

    const n = count();
    // a conversation opens at its newest message, the list at its top
    if (where !== lastPlace) main.scrollTop = where === 'chat' || where.startsWith('detail:') ? main.scrollHeight : 0;
    else if (n > lastCount && (nearBottom || where !== 'list')) main.scrollTop = main.scrollHeight;
    else main.scrollTop = scroll;
    const chosen = a && a.state === 'previewing' ? `${a.id}:${a.chosenID}` : null;
    if (chosen && chosen !== lastChosen) main.querySelector('.cw-card.is-chosen')?.scrollIntoView({ block: 'nearest' });
    lastChosen = chosen;
    lastPlace = where;
    lastCount = n;
  }

  function renderHeader() {
    const a = activeAnnotation();
    const atHome = ui.view === 'list' && !a;
    const talking = ui.view === 'chat' && !a ? readerOfChat() : null;
    const key = JSON.stringify([atHome, ui.view, ui.reading, !!a, state.page, state.chat?.busy, state.chat?.messages?.length > 0, canPlan(), state.site?.state,
      ui.view === 'reading' && audienceOf(ui.reading)?.name, talking?.name ?? null, state.chat?.audienceID ?? null]);
    if (keys.header === key) return;
    const wasHome = keys.home;
    keys.header = key;
    keys.home = atHome;
    if (wasHome !== atHome) {
      lead.replaceChildren(atHome
        ? h('span', { class: 'cw-mark', title: 'Copywriter', role: 'img', 'aria-label': 'Copywriter' }, mark())
        : iconButton(ArrowLeft, 'Back', { 'data-action': 'back', onclick: back }));
    }
    const reader = ui.view === 'reading' && !a ? audienceOf(ui.reading) : null;
    if (talking) {
      // talking to a reader: who, as the conversation shows them
      heading.replaceChildren(h('span', { class: 'cw-avatar', 'aria-hidden': 'true' }, initials(talking.name)), h('span', { class: 'cw-heading-name' }, talking.name));
      heading.classList.add('is-reader');
      heading.dataset.audience = talking.id;
      heading.title = `Talking to ${talking.name}${talking.description ? `: ${talking.description}` : ''}`;
    } else {
      heading.classList.remove('is-reader');
      delete heading.dataset.audience;
      heading.textContent = ui.view === 'settings' ? 'Settings' : reader ? reader.name : ui.view === 'plan' && !a ? 'Revise page' : ui.view === 'site' && !a ? 'Site' : ui.view === 'changes' && !a ? 'Changes' : (state.page?.title || state.page?.url || '');
      heading.title = ui.view === 'settings' ? '' : reader ? `Read as ${reader.name}: ${state.page?.url ?? ''}`
        : [state.page?.kind, state.page?.url].filter(Boolean).join(' · ');
    }
    moreAnchor.hidden = !a;
    planButton.hidden = !!a || !((ui.view === 'list' && canPlan()) || ui.view === 'plan');
    planButton.setAttribute('aria-pressed', String(ui.view === 'plan'));
    siteButton.hidden = !!a || !state.site || state.site.state === 'none' || ui.view === 'settings';
    siteButton.setAttribute('aria-pressed', String(ui.view === 'site'));
    siteButton.classList.toggle('cw-busy', state.site?.state === 'reading' && ui.view !== 'site');
    chatButton.hidden = !!a;
    newChatButton.hidden = ui.view !== 'chat' || !!a || (!state.chat?.messages?.length && !state.chat?.audienceID);
    newChatButton.disabled = !!state.chat?.busy;  // the reply on its way belongs to this conversation
    chatButton.setAttribute('aria-pressed', String(ui.view === 'chat'));
    chatButton.classList.toggle('cw-busy', !!state.chat?.busy && ui.view !== 'chat');
    settingsButton.setAttribute('aria-pressed', String(ui.view === 'settings'));
  }

  function renderBanner() {
    const key = JSON.stringify([state.selection?.text ?? null, state.selection?.fits, ui.view, state.status]);
    if (keys.banner === key) return;
    keys.banner = key;
    banner.replaceChildren(...[selectionBanner()].filter(Boolean));
  }

  function render() {
    scheduled = false;
    if (!alive) return;
    // the reviewer ended a recording the panel thinks is on (an error, a
    // stop from elsewhere); until record.start was seen, the press holds
    if (rec.active && !rec.pendingStart && state.recording?.state !== 'recording') {
      Object.assign(rec, { active: false, toggled: false });
      clearInterval(rec.timer);
    }
    renderHeader();
    renderMain();
    // the checklist and a reader's conversation want room: the sheet rises to its high size
    // and so do rewrites side by side, to compare, until one is previewed (the page then shows above)
    const shown = activeAnnotation();
    const comparing = shown?.state === 'suggested' && shown.suggestions?.at(-1)?.audienceID !== undefined;
    const nowTall = comparing || (!shown && (ui.view === 'reading' || ui.view === 'plan' || ui.view === 'site' || ui.view === 'changes' || (ui.view === 'chat' && !!state.chat?.audienceID)));
    if (nowTall !== tall) { tall = nowTall; try { onTall?.(tall); } catch { /* the host's */ } }
    renderBanner();
    placeMenus();
    paintComposer();
  }

  const unsubscribe = reviewer.subscribe((next) => {
    if (next?.recording?.state === 'recording') rec.pendingStart = false;
    state = next;
    if (!scheduled) { scheduled = true; queueMicrotask(render); }
  });

  // Escape goes back: a menu, a recording, an edit, then a view.
  panel.addEventListener('keydown', (event) => {
    pointer = 'keyboard';
    if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
      const menu = event.target.closest?.('.cw-menu');
      if (!menu) return;
      const items = [...menu.querySelectorAll('button:not([disabled])')];
      const at = items.indexOf(event.target);
      items[(at + (event.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length]?.focus();
      event.preventDefault();
      return;
    }
    if (event.key !== 'Escape' || event.defaultPrevented) return;
    event.preventDefault();
    if (ui.menu) closeMenu(true);
    else if (rec.active) stopRecording();
    else if (state.picking) send({ type: 'pick.stop' });
    else if (event.target === textarea && textarea.value) textarea.select();
    else if (ui.editing) { ui.editing = null; render(); }
    else if (ui.view !== 'list' || activeAnnotation()) back();
  });

  // a press outside an open menu closes it
  panel.addEventListener('pointerdown', (event) => {
    pointer = event.pointerType;
    if (!ui.menu) return;
    const anchor = panel.querySelector(`[data-anchor="${ui.menu}"]`);
    if (anchor && !anchor.contains(event.target)) { ui.menu = null; render(); }
  });

  render();

  return {
    unmount() {
      if (!alive) return;
      if (rec.active) stopRecording();
      alive = false;
      clearInterval(rec.timer);
      clearInterval(ticker);
      unsubscribe?.();
      panel.remove();
      if (ownStyle) style.remove();
    },
  };
}
