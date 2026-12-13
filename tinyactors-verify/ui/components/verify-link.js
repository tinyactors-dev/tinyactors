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
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px) scale(${k.toFixed(3)})`;
  }
  label(text, alpha) {
    const el = this.querySelector('.name');
    if (!el) return;
    if (el.textContent !== text) el.textContent = text;
    el.style.opacity = alpha.toFixed(2); el.hidden = alpha < 0.02;
  }
  changed() {
    const wave = this.querySelector('.wave');
    if (!wave) return;
    wave.classList.remove('go'); void wave.offsetWidth; wave.classList.add('go');
  }
}
customElements.define('verify-link', VerifyLink);
