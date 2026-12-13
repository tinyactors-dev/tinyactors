import './verify-icon.js';
import { CONDITION } from '../lib/colors.js';

// <verify-link condition="down">: the badge on a connection, showing its
// condition as an icon in its colour. A change sends a shockwave along it;
// anything but `up` keeps it marked.
class VerifyLink extends HTMLElement {
  static observedAttributes = ['condition'];
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = '<div class="wave"></div><div class="badge"><verify-icon></verify-icon></div><span class="name"></span>';
    this.attributeChangedCallback();
  }
  attributeChangedCallback() {
    const c = CONDITION[this.getAttribute('condition')] ?? CONDITION.up;
    this.style.setProperty('--condition', c.color);
    this.querySelector('verify-icon')?.setAttribute('name', c.icon);
  }
  place(x, y, k) {
    this.scale = k;
    this.at = { x, y, r: 16 * k };
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px) scale(${k.toFixed(3)})`;
  }
  label(text, alpha) {
    const el = this.querySelector('.name');
    if (!el) return;
    if (el.textContent !== text) { el.textContent = text; this.nameSize = undefined; }
    this.nameAlpha = alpha;
  }
  get nameBox() {
    const el = this.querySelector('.name');
    if (!this.nameSize && el && el.textContent) { const r = el.getBoundingClientRect(); if (r.width) this.nameSize = { w: r.width, h: r.height }; }
    return this.nameSize ?? { w: (el?.textContent.length ?? 0) * 7, h: 14 };
  }
  setName(dx, dy, shown) {
    const el = this.querySelector('.name');
    if (!el) return;
    const k = this.scale || 1;
    const a = shown ? this.nameAlpha : 0;
    el.style.setProperty('--lx', `${(dx / k).toFixed(0)}px`);
    el.style.setProperty('--ly', `${(dy / k).toFixed(0)}px`);
    el.style.opacity = a.toFixed(2); el.hidden = a < 0.02;
  }
  changed() {
    const wave = this.querySelector('.wave');
    if (!wave) return;
    wave.classList.remove('go'); void wave.offsetWidth; wave.classList.add('go');
  }
}
customElements.define('verify-link', VerifyLink);
