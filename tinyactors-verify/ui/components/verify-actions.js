import './verify-icon.js';

// <verify-actions>: what can be done to the thing just tapped, right there.
// A ring of icons around it (a link's conditions) or a short list beside it
// (a person's buttons, the clock's controls), each named as its command
// names it. A tap runs it; a tap elsewhere or Escape closes.
//   open({ x, y, ring, items: [{ icon, label, on, run }] })   close()
class VerifyActions extends HTMLElement {
  connectedCallback() {
    this.hidden = true;
    addEventListener('pointerdown', (e) => { if (!this.hidden && !this.contains(e.target)) this.close(); }, true);
    addEventListener('keydown', (e) => { if (e.key === 'Escape' && !this.hidden) { this.close(); e.stopPropagation(); } }, true);
  }
  get isOpen() { return !this.hidden; }
  open({ x, y, ring = false, items }) {
    this.replaceChildren();
    this.toggleAttribute('ring', ring);
    const n = items.length;
    items.forEach((item, i) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.toggleAttribute('on', !!item.on);
      b.innerHTML = '<verify-icon></verify-icon><span></span>';
      b.querySelector('verify-icon').setAttribute('name', item.icon ?? 'circle');
      b.querySelector('span').textContent = item.label;
      b.title = item.label;
      b.addEventListener('click', async () => { this.close(); await item.run(); });
      if (ring) {
        const a = -Math.PI / 2 + (i / n) * Math.PI * 2;
        const R = Math.max(62, n * 13);
        b.style.setProperty('--dx', `${(Math.cos(a) * R).toFixed(1)}px`);
        b.style.setProperty('--dy', `${(Math.sin(a) * R).toFixed(1)}px`);
        b.style.transitionDelay = `${i * 25}ms`;
      }
      this.append(b);
    });
    this.hidden = false;
    // a list stays on screen: beside the point, flipped when it would leave
    const w = this.offsetWidth; const h = this.offsetHeight;
    const left = ring ? x : x + 24 + w > innerWidth - 8 ? x - 24 - w : x + 24;
    const top = ring ? y : Math.max(8, Math.min(y - h / 2, innerHeight - 110 - h));
    this.style.transform = `translate(${left.toFixed(0)}px, ${top.toFixed(0)}px)`;
    requestAnimationFrame(() => this.classList.add('in'));
  }
  close() { this.classList.remove('in'); this.hidden = true; }
}
customElements.define('verify-actions', VerifyActions);
