import { ranked, things } from '../lib/values.js';

// <verify-data>: what an actor holds, beside its body, as its chart names it.
// `rows` (zoomed out, 1 or 2): only its key collections, each a row of small
// bodies keyed by identity with their revision or status (`files` ● orders
// 5b53692). Without `rows` (zoomed in): every variable, in the chart's order.
// A value a step just changed pulses.
//   show(actor, { rows, meta })   place(x, y, alpha)
class VerifyData extends HTMLElement {
  show(actor, { rows, meta }) {
    const brief = !!rows;
    if (actor.variablesSeen !== actor.variables) { actor.variablesSeen = actor.variables; actor.variablesText = JSON.stringify(actor.variables); }
    const now = performance.now();
    const fresh = (name) => now - (actor.changed?.[name]?.at ?? -1e9) < 1600;
    const signature = `${rows}|${actor.variablesText}|${Object.keys(actor.changed ?? {}).filter(fresh).join()}`;
    if (signature === this.signature) return;
    this.signature = signature;
    const all = things(actor.variables, meta);
    const list = rows ? ranked(all).filter((t) => t.kind === 'collection' && t.items.length).slice(0, rows) : all;
    this.toggleAttribute('brief', brief);
    this.hidden = !list.length;
    this.replaceChildren(...list.slice(0, 14).map((t) => {
      const row = document.createElement('div');
      row.className = `row ${t.kind}`;
      if (fresh(t.name)) { row.classList.add('changed'); row.title = `changed by step ${actor.changed[t.name].step}`; }
      const name = document.createElement('span');
      name.className = 'var';
      name.textContent = t.name;
      row.append(name);
      if (t.kind === 'value') {
        const v = document.createElement('span'); v.className = 'val'; v.textContent = t.text; row.append(v);
      } else {
        const max = brief ? 3 : 10;
        for (const item of t.items.slice(0, max)) {
          const chip = document.createElement('span');
          chip.className = 'item';
          chip.innerHTML = '<i></i><b></b><em></em>';
          chip.querySelector('b').textContent = item.key;
          chip.querySelector('em').textContent = item.mark;
          row.append(chip);
        }
        if (t.items.length > max) { const more = document.createElement('span'); more.className = 'more'; more.textContent = `+${t.items.length - max}`; row.append(more); }
        if (!t.items.length) { const none = document.createElement('span'); none.className = 'val'; none.textContent = '∅'; row.append(none); }
      }
      return row;
    }));
  }
  // x, y: the screen point beside the body; alpha its opacity.
  place(x, y, alpha) {
    // brief, it hangs centred under its body's name; full (`left`), it ends left of the body's moons
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)${this.hasAttribute('brief') ? ' translateX(-50%)' : this.hasAttribute('left') ? ' translateX(-100%)' : ''}`;
    this.style.opacity = alpha.toFixed(2);
  }
}
customElements.define('verify-data', VerifyData);
