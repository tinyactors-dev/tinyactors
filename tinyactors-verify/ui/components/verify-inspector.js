import './verify-icon.js';

// <verify-inspector>: the whole of an actor's data, as its chart names it: a
// tree where an object or array opens and closes, a value that a step just
// changed marked with that step. Opened by a tap on what a body holds.
//   show(actor)   close()
class VerifyInspector extends HTMLElement {
  connectedCallback() {
    this.hidden = true;
    this.innerHTML = '<header><span class="who"></span><button type="button" class="x" title="Close" aria-label="Close"><verify-icon name="x"></verify-icon></button></header><div class="tree"></div>';
    this.querySelector('.x').addEventListener('click', () => this.close());
    addEventListener('keydown', (e) => { if (e.key === 'Escape' && !this.hidden) { this.close(); e.stopPropagation(); } }, true);
  }
  get isOpen() { return !this.hidden; }
  show(actor) {
    this.actor = actor;
    this.querySelector('.who').textContent = actor.name ?? actor.chart;
    const tree = this.querySelector('.tree');
    tree.replaceChildren(...Object.entries(actor.variables ?? {}).map(([k, v]) => this.#node(k, v, 0, actor.changed?.[k])));
    this.hidden = false;
  }
  close() { this.hidden = true; }
  #node(key, value, depth, changed) {
    const open = depth < 1;
    if (value && typeof value === 'object') {
      const d = document.createElement('details');
      d.open = open && Object.keys(value).length <= 12;
      const s = document.createElement('summary');
      s.innerHTML = '<b></b> <i></i>';
      s.querySelector('b').textContent = key;
      s.querySelector('i').textContent = Array.isArray(value) ? `[${value.length}]` : `{${Object.keys(value).length}}`;
      if (changed) { s.classList.add('changed'); s.title = `changed by step ${changed.step}`; }
      d.append(s, ...Object.entries(value).map(([k, v]) => this.#node(k, v, depth + 1)));
      return d;
    }
    const row = document.createElement('div');
    row.className = 'leaf';
    row.innerHTML = '<b></b> <span></span>';
    row.querySelector('b').textContent = key;
    row.querySelector('span').textContent = typeof value === 'string' ? JSON.stringify(value) : String(value);
    if (changed) { row.classList.add('changed'); row.title = `changed by step ${changed.step}`; }
    return row;
  }
}
customElements.define('verify-inspector', VerifyInspector);
