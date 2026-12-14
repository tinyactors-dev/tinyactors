import './verify-icon.js';

// <verify-palette>: every action a person can take now, from /api/commands:
// each link's faults, each driver's events, questions, time, grouped by the
// link, actor or question they act on. Opens with ⌘K, Ctrl+K or /; typing
// filters; the commands of what is selected come first.
//   open({ store, targets, query, only })   close()   Events: `run` { command }.
const GROUP_ICONS = { links: 'cable', drivers: 'hand', choices: 'circle-help', time: 'clock', rewind: 'history' };
const CONDITION_ICONS = { up: 'wifi', down: 'wifi-off', slow: 'snail', failing: 'triangle-alert', lossy: 'mail-x', duplicating: 'copy', reordering: 'shuffle' };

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
    this.list.addEventListener('click', (e) => { const li = e.target.closest('li[data-i]'); if (li) this.#run(this.items[Number(li.dataset.i)]); });
    this.list.addEventListener('pointermove', (e) => { const li = e.target.closest('li[data-i]'); if (li && Number(li.dataset.i) !== this.index) { this.index = Number(li.dataset.i); this.#mark(); } });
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

  // One section per link, actor or question, its icon and name once; each row says only what differs.
  #section(c) {
    const { store } = this;
    const desk = this.closest('verify-app').querySelector('verify-desk');
    if (c.group === 'links' && c.name !== 'processor.send') {
      const link = store.links.get(c.args?.link);
      return { key: `link:${c.args?.link}`, icon: CONDITION_ICONS[link?.condition] ?? 'cable', name: link ? (link.from ? `${link.from} to ${link.to}` : `To ${link.to}`) : c.args?.link, row: c.args?.condition };
    }
    if (c.group === 'drivers' || c.name === 'processor.send') {
      const actor = store.actors.get(String(c.args?.actor));
      return { key: `actor:${c.args?.actor}`, icon: store.look(store.part(actor?.group)).icon, name: actor?.name ?? actor?.chart ?? c.args?.actor, row: desk.catalog.events?.[actor?.chart]?.[c.args?.event]?.title || c.args?.event || c.title };
    }
    if (c.group === 'choices') {
      const q = store.choices.get(c.args?.id);
      return { key: `choice:${c.args?.id}`, icon: 'circle-help', name: q?.question ?? c.args?.id, row: desk.choiceLabel(store.actors.get(q?.actor),c.args.value) };
    }
    return { key: c.group ?? 'other', icon: GROUP_ICONS[c.group] ?? 'dot', name: '', row: c.title ?? c.name };
  }

  #render() {
    const words = this.input.value.toLowerCase().split(/\s+/).filter(Boolean);
    const text = (c, s) => `${s.name} ${s.row} ${c.title ?? c.name} ${c.group ?? ''} ${c.name} ${Object.values(c.args ?? {}).join(' ')}`.toLowerCase();
    const rank = (c) => (this.targets.includes(c.target) ? 0 : 1) * 10 + (['choices', 'drivers', 'links', 'time', 'rewind'].indexOf(c.group) + 1 || 6);
    const matching = this.commands.map((c) => ({ c, s: this.#section(c) })).filter(({ c, s }) => words.every((w) => text(c,s).includes(w)));
    const order = new Map();
    for (const { c, s } of matching) order.set(s.key, Math.min(order.get(s.key) ?? Infinity, rank(c)));
    matching.sort((a, b) => order.get(a.s.key) - order.get(b.s.key) || (a.s.key < b.s.key ? -1 : a.s.key > b.s.key ? 1 : 0));
    this.items = matching.map(({ c }) => c);
    this.list.innerHTML = '';
    let section;
    matching.slice(0, 120).forEach(({ c, s }, i) => {
      if (s.key !== section) {
        section = s.key;
        const head = document.createElement('li');
        head.className = `head ${c.group ?? ''}`;
        head.role = 'presentation';
        if (this.targets.includes(c.target)) head.classList.add('here');
        head.innerHTML = `<verify-icon name="${s.icon}"></verify-icon><span></span>`;
        head.querySelector('span').textContent = s.name;
        this.list.append(head);
      }
      const li = document.createElement('li');
      li.dataset.i = i;
      li.role = 'option';
      li.className = c.group ?? '';
      li.innerHTML = `<verify-icon name="${c.icon ?? 'circle'}"></verify-icon><span></span>`;
      li.querySelector('span').textContent = s.row;
      this.list.append(li);
    });
    this.#mark();
  }
  #mark() {
    for (const li of this.list.querySelectorAll('li[data-i]')) li.setAttribute('aria-selected', String(Number(li.dataset.i) === this.index));
    this.list.querySelector(`li[data-i="${this.index}"]`)?.scrollIntoView({ block: 'nearest' });
  }
  async #run(command) {
    if (!command) return;
    if (['driver.send','processor.send'].includes(command.name) && this.store.mode === 'simulation') {
      this.close();
      const desk = this.closest('verify-app').querySelector('verify-desk');
      return desk.edit(command).catch(error => desk.notify(error.message));
    }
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
