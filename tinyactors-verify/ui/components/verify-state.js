import './verify-icon.js';

// <verify-state kind="atomic|compound|parallel|final|history|root" name="charging">:
// one state of the chart in focus, a box where layoutChart put it. Its
// name is the chart's id, sized with the zoom; a final state is ringed
// twice (no glyph: its name needs the room), a history state shows its glyph, a parallel state's regions are
// dashed. Lit while active; flares when a step enters it.
class VerifyState extends HTMLElement {
  static observedAttributes = ['name', 'kind'];
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = '<div class="box"><verify-icon class="glyph"></verify-icon><span class="name"></span></div>';
    this.attributeChangedCallback();
  }
  attributeChangedCallback() {
    const name = this.querySelector('.name');
    if (!name) return;
    name.textContent = this.getAttribute('name') ?? '';
    const kind = this.getAttribute('kind');
    this.querySelector('.glyph').setAttribute('name', kind === 'history' ? 'history' : '');
  }
  // x, y: the top-left corner in px; w, h its size; font the name's px; alpha its opacity.
  place(x, y, w, h, font, alpha) {
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`;
    this.style.width = `${w.toFixed(1)}px`;
    this.style.height = `${h.toFixed(1)}px`;
    this.style.setProperty('--font', `${font.toFixed(1)}px`);
    this.style.setProperty('--name-alpha', alpha.toFixed(2));
  }
  set color(c) { if (c !== this._color) { this._color = c; this.style.setProperty('--body', c); } }
  entered() { this.classList.remove('flare'); void this.offsetWidth; this.classList.add('flare'); }
}
customElements.define('verify-state', VerifyState);
