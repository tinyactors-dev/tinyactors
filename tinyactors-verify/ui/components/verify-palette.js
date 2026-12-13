import './verify-icon.js';

// <verify-palette>: every action a person can take now, from /api/commands:
// each link's faults, each driver's events, time. Opens with ⌘K, Ctrl+K or
// /; typing filters; the commands of what is selected come first.
//   open({ store, targets, query, only })   close()   Events: `run` { command }.
const GROUP_ICONS = { links: 'cable', drivers: 'hand', choices: 'circle-help', time: 'clock', rewind: 'rewind' };

class VerifyPalette extends HTMLElement {
  commands = [];
  items = [];
  index = 0;
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = `<div class="scrim"></div><div class="box" role="dialog" aria-label="Commands">
      <label><verify-icon name="search"></verify-icon><input type="text" spellcheck="false" autocomplete="off" aria-label="Command"></label>
      <ul role="listbox"></ul><p class="error" hidden></p></div>`;
    this.input = this.querySelector('input');
    this.list = this.querySelector('ul');
    this.hidden = true;
    this.querySelector('.scrim').addEventListener('click', () => this.close());
    this.input.addEventListener('input', () => { this.index = 0; this.#render(); });
    this.input.addEventListener('keydown', (e) => {
      if (e.key === 'ArrowDown') { this.index = Math.min(this.items.length - 1, this.index + 1); this.#render(); e.preventDefault(); }
      else if (e.key === 'ArrowUp') { this.index = Math.max(0, this.index - 1); this.#render(); e.preventDefault(); }
      else if (e.key === 'Enter') { this.#run(this.items[this.index]); e.preventDefault(); }
      else if (e.key === 'Escape') { this.close(); e.preventDefault(); e.stopPropagation(); }
    });
    this.list.addEventListener('click', (e) => { const li = e.target.closest('li'); if (li) this.#run(this.items[Number(li.dataset.i)]); });
    this.list.addEventListener('pointermove', (e) => { const li = e.target.closest('li'); if (li && Number(li.dataset.i) !== this.index) { this.index = Number(li.dataset.i); this.#mark(); } });
  }

  async open({ store, targets = [], query = '', only } = {}) {
    this.store = store;
    this.only = only;
    this.targets = targets.filter(Boolean);
    this.input.value = query;
    this.index = 0;
    this.querySelector('.error').hidden = true;
    this.hidden = false;
    requestAnimationFrame(() => this.classList.add('in'));
    this.input.focus();
    this.commands = (await store.commands()).filter(only ?? (() => true));
    this.#render();
  }
  close() {
    this.classList.remove('in');
    setTimeout(() => { if (!this.classList.contains('in')) this.hidden = true; }, 160);
    this.input.blur();
  }
  get isOpen() { return !this.hidden; }

  #render() {
    const words = this.input.value.toLowerCase().split(/\s+/).filter(Boolean);
    const text = (c) => `${c.title ?? c.name} ${c.group ?? ''} ${c.name} ${Object.values(c.args ?? {}).join(' ')}`.toLowerCase();
    const rank = (c) => (this.targets.includes(c.target) ? 0 : 1) * 10 + (['choices', 'links', 'drivers', 'time'].indexOf(c.group) + 1 || 5);
    this.items = this.commands.filter((c) => words.every((w) => text(c).includes(w))).sort((a, b) => rank(a) - rank(b));
    this.list.innerHTML = '';
    this.items.slice(0, 80).forEach((c, i) => {
      const li = document.createElement('li');
      li.dataset.i = i;
      li.role = 'option';
      li.className = c.group ?? '';
      if (this.targets.includes(c.target)) li.classList.add('here');
      li.innerHTML = `<verify-icon name="${c.icon ?? 'circle'}"></verify-icon><span></span><verify-icon class="group" name="${GROUP_ICONS[c.group] ?? 'dot'}"></verify-icon>`;
      li.querySelector('span').textContent = c.title ?? c.name;
      this.list.append(li);
    });
    this.#mark();
  }
  #mark() {
    for (const li of this.list.children) li.setAttribute('aria-selected', String(Number(li.dataset.i) === this.index));
    this.list.children[this.index]?.scrollIntoView({ block: 'nearest' });
  }
  async #run(command) {
    if (!command) return;
    const answer = await this.store.run(command.name, command.args);
    if (answer.ok === false) {
      const p = this.querySelector('.error');
      p.textContent = answer.error ?? 'refused';
      p.hidden = false;
      return;
    }
    this.close();
    this.dispatchEvent(new CustomEvent('run', { detail: { command } }));
  }
}
customElements.define('verify-palette', VerifyPalette);
