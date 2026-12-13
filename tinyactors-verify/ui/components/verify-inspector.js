import './verify-icon.js';
import { present } from '../lib/presentation.js';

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
    const tree = this.querySelector('.tree');
    const updating = this.isOpen && this.actor?.id === actor.id;
    const opened = new Map();
    if (updating) for (const d of tree.querySelectorAll('details')) opened.set(d.dataset.field, d.open);
    const scroll = updating ? tree.scrollTop : 0;
    this.actor = actor;
    this.querySelector('.who').textContent = actor.name ?? actor.chart;
    const meta = this.closest('verify-app')?.store?.part(actor.group)?.meta;
    tree.innerHTML = present(actor.variables ?? {}, { ...meta, changed: actor.changed });
    for (const d of tree.querySelectorAll('details')) if (opened.has(d.dataset.field)) d.open = opened.get(d.dataset.field);
    this.hidden = false;
    tree.scrollTop = scroll;
  }
  close() { this.hidden = true; }
}
customElements.define('verify-inspector', VerifyInspector);
